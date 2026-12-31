// Reference engine: one record at a time, straightforward and easy to verify.
// The vectorized engine is tested against it.
#include "vex/exec/eval.hpp"
#include "vex/exec/executor.hpp"
#include "vex/exec/schema.hpp"
#include "vex/scan/lines.hpp"

#include <cmath>
#include <memory>

namespace vex::exec {

Value to_value(const json::RawValue& raw, std::string& scratch) {
    switch (raw.type) {
    case json::ValueType::Missing:
    case json::ValueType::Null:
        return Value::null();
    case json::ValueType::Bool:
        return Value::of_bool(raw.raw[0] == 't');
    case json::ValueType::Number: {
        Num x;
        return parse_num(raw.raw, x) ? Value::of_num(x) : Value::null();
    }
    case json::ValueType::String:
        if (!raw.escaped) {
            return Value::of_string(raw.raw);
        }
        scratch.clear();
        if (!json::unescape(raw.raw, scratch)) {
            return Value::of_string(raw.raw); // keep the escaped text rather than lose it
        }
        return Value::of_string(scratch);
    case json::ValueType::Object:
    case json::ValueType::Array:
        return Value::of_string(raw.raw);
    }
    return Value::null();
}

Value csv_value(const csv::RawField& field, std::string& scratch) {
    if (!field.present || (field.text.empty() && !field.quoted)) {
        return Value::null();
    }
    const char first = field.text.empty() ? '\0' : field.text[0];
    Num x;
    if (((first >= '0' && first <= '9') || first == '-') && parse_num(field.text, x)) {
        const bool plain = field.text.find('.') == std::string_view::npos;
        const std::size_t e = field.text.find_first_of("eE");
        const bool code = plain && e != std::string_view::npos && field.text[e + 1] != '-' &&
                          field.text[e + 1] != '+';
        const bool huge = plain && std::fabs(x.value) >= 18446744073709551616.0;
        const std::size_t d = first == '-' ? 1 : 0; // the first digit
        const bool padded = field.text[d] == '0' && d + 1 < field.text.size() &&
                            field.text[d + 1] >= '0' && field.text[d + 1] <= '9';
        if (!code && !huge) {
            return padded ? Value::of_padded_number(field.text, x) : Value::of_num(x);
        }
    }
    if (!field.escaped) {
        return Value::of_string(field.text);
    }
    scratch.clear();
    csv::unescape(field.text, scratch);
    return Value::of_string(scratch);
}

Value binary_value(const char* record, const BinaryField& field) {
    // 64-bit integer fields are read exactly (IDs, nanosecond timestamps).
    if (field.kind == BinaryField::Kind::U64 || field.kind == BinaryField::Kind::I64) {
        return Value::of_num(read_integer_field(record, field));
    }
    const double x = read_field(record, field);
    return std::isnan(x) ? Value::null() : Value::of_number(x); // NaN reads as NULL
}

namespace {

class RowScanner final : public RecordScanner {
public:
    RowScanner(const Plan& plan, Partial& out, const CsvLayout* layout)
        : plan_(plan), out_(out), layout_(layout), field_set_(plan.fields), extractor_(field_set_),
          raw_(plan.fields.size()), fields_(plan.fields.size()), scratch_(plan.fields.size()),
          keys_(plan.group_keys.size()) {
        ctx_.fields = fields_.data();
        if (layout != nullptr) {
            csv_ = std::make_unique<csv::Extractor>(layout->slot_column, layout->columns,
                                                    layout->delimiter);
            csv_raw_.resize(plan.fields.size());
        }
        if (plan.format == SourceFormat::Binary) {
            for (const auto& path : plan.fields) {
                binary_fields_.push_back(&plan.schema.fields[static_cast<std::size_t>(
                    schema_index(plan.schema, path[0]))]);
            }
        }
    }

    void scan(std::string_view data) override {
        out_.stats.bytes += data.size();
        if (plan_.format == SourceFormat::Binary) {
            run_binary(data);
            return;
        }
        if (layout_ != nullptr) {
            run_reader(csv::RecordReader(data, layout_->delimiter));
        } else {
            run_reader(scan::LineReader(data));
        }
    }

private:
    template <typename Reader>
    void run_reader(Reader reader) {
        std::string_view line;
        while (reader.next(line)) {
            ++out_.stats.records;
            if (!load(line)) {
                continue;
            }
            ctx_.line = line;
            ctx_.begin_record();
            if (plan_.where && !passes(*plan_.where, ctx_)) {
                continue;
            }
            ++out_.stats.matched;
            if (plan_.aggregate) {
                accumulate();
            } else if (!project()) {
                out_.stopped_early = true;
                return;
            }
        }
    }

    void run_binary(std::string_view data) {
        const std::size_t size = plan_.schema.record_size;
        const std::size_t count = data.size() / size;
        if (data.size() % size != 0) {
            ++out_.stats.malformed; // trailing partial record
        }
        for (std::size_t r = 0; r < count; ++r) {
            const char* record = data.data() + r * size;
            ctx_.begin_record();
            ++out_.stats.records;
            for (std::size_t i = 0; i < binary_fields_.size(); ++i) {
                fields_[i] = binary_value(record, *binary_fields_[i]);
            }
            if (plan_.where && !passes(*plan_.where, ctx_)) {
                continue;
            }
            ++out_.stats.matched;
            if (plan_.aggregate) {
                accumulate();
            } else if (!project()) {
                out_.stopped_early = true;
                return;
            }
        }
    }

    bool load(std::string_view line) {
        if (plan_.format == SourceFormat::Lines) {
            return true;
        }
        const auto status =
            csv_ ? csv_->extract(line, csv_raw_) : extractor_.extract(line, raw_.data());
        if (status == json::LineStatus::Empty) {
            return false;
        }
        if (status == json::LineStatus::Malformed) {
            ++out_.stats.malformed;
            return false;
        }
        for (std::size_t i = 0; i < raw_.size(); ++i) {
            fields_[i] = csv_ ? csv_value(csv_raw_[i], scratch_[i]) : to_value(raw_[i], scratch_[i]);
        }
        return true;
    }

    void accumulate() {
        for (std::size_t i = 0; i < keys_.size(); ++i) {
            keys_[i] = eval(*plan_.group_keys[i], ctx_);
        }
        const std::uint32_t group = out_.groups.find_or_insert(keys_.data(), keys_.size());
        if (group == out_.aggs.size()) {
            out_.aggs.emplace_back(plan_.aggs.size());
        }
        auto& states = out_.aggs[group];
        for (std::size_t i = 0; i < plan_.aggs.size(); ++i) {
            const AggSpec& spec = plan_.aggs[i];
            if (!spec.arg) {
                agg_count_row(states[i]);
            } else {
                agg_update(spec.func, states[i], eval(*spec.arg, ctx_));
            }
        }
    }

    // Returns false once LIMIT rows were collected and no sort is pending.
    bool project() {
        std::vector<Cell> row;
        row.reserve(plan_.outputs.size());
        for (const auto& output : plan_.outputs) {
            row.push_back(Cell::from(eval(*output, ctx_)));
        }
        out_.rows.push_back(std::move(row));
        return !(plan_.sort.empty() && plan_.limit && out_.rows.size() >= *plan_.limit);
    }

    const Plan& plan_;
    Partial& out_;
    const CsvLayout* layout_;
    std::unique_ptr<csv::Extractor> csv_;
    std::vector<csv::RawField> csv_raw_;
    json::FieldSet field_set_;
    json::Extractor extractor_;
    std::vector<json::RawValue> raw_;
    std::vector<Value> fields_;
    std::vector<std::string> scratch_;
    std::vector<Value> keys_;
    std::vector<const BinaryField*> binary_fields_;
    EvalContext ctx_;
};

} // namespace

void scan_rows(const Plan& plan, std::string_view data, Partial& out, const CsvLayout* layout) {
    if (plan.limit && *plan.limit == 0 && !plan.aggregate) {
        return;
    }
    make_row_scanner(plan, out, layout)->scan(data);
}

std::unique_ptr<RecordScanner> make_row_scanner(const Plan& plan, Partial& out,
                                                const CsvLayout* layout) {
    return std::make_unique<RowScanner>(plan, out, layout);
}

} // namespace vex::exec
