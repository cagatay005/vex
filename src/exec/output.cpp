#include "vex/exec/output.hpp"

#include <cerrno>
#include <cmath>
#include <cstring>

namespace vex::exec {

namespace {

constexpr std::size_t kMaxTableCell = 120;

bool is_continuation(unsigned char c) noexcept { return (c & 0xC0) == 0x80; }

// Cuts to at most `width` display columns, ending with "..." when shortened.
std::string shorten(const std::string& text, std::size_t width) {
    if (display_width(text) <= width) {
        return text;
    }
    std::string out;
    std::size_t cols = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (!is_continuation(c)) {
            if (cols == width - 3) {
                break;
            }
            ++cols;
        }
        out += text[i];
    }
    return out + "...";
}

std::string table_text(const Cell& c) {
    switch (c.type) {
    case Type::Null:
        return "NULL";
    case Type::Bool:
        return c.boolean ? "true" : "false";
    case Type::Number:
        return format_num_display(Num{c.number, c.wide});
    case Type::String: {
        std::string s = c.text;
        for (auto& ch : s) {
            if (ch == '\n' || ch == '\t' || ch == '\r') {
                ch = ' ';
            }
        }
        return shorten(s, kMaxTableCell);
    }
    }
    return "";
}

void pad(std::string& out, std::size_t n) { out.append(n, ' '); }

std::string render_table(const ResultTable& t) {
    const std::size_t ncol = t.columns.size();
    std::vector<std::vector<std::string>> cells(t.rows.size(), std::vector<std::string>(ncol));
    std::vector<std::size_t> width(ncol);
    std::vector<bool> numeric(ncol, true);
    for (std::size_t c = 0; c < ncol; ++c) {
        width[c] = display_width(t.columns[c]);
    }
    for (std::size_t r = 0; r < t.rows.size(); ++r) {
        for (std::size_t c = 0; c < ncol; ++c) {
            cells[r][c] = table_text(t.rows[r][c]);
            width[c] = std::max(width[c], display_width(cells[r][c]));
            if (t.rows[r][c].type != Type::Number && t.rows[r][c].type != Type::Null) {
                numeric[c] = false;
            }
        }
    }

    std::string out;
    auto line = [&](const std::vector<std::string>& row) {
        for (std::size_t c = 0; c < ncol; ++c) {
            if (c > 0) {
                out += "  ";
            }
            const std::size_t gap = width[c] - display_width(row[c]);
            const bool right = numeric[c] && !t.rows.empty();
            if (right) {
                pad(out, gap);
            }
            out += row[c];
            if (!right && c + 1 < ncol) {
                pad(out, gap);
            }
        }
        out += '\n';
    };
    line(t.columns);
    std::vector<std::string> rule(ncol);
    for (std::size_t c = 0; c < ncol; ++c) {
        rule[c] = std::string(width[c], '-');
    }
    line(rule);
    for (const auto& row : cells) {
        line(row);
    }
    out += "(" + std::to_string(t.rows.size()) + (t.rows.size() == 1 ? " row)\n" : " rows)\n");
    return out;
}

std::string csv_field(const Cell& c) {
    std::string s;
    switch (c.type) {
    case Type::Null:
        return "";
    case Type::Bool:
        return c.boolean ? "true" : "false";
    case Type::Number:
        return format_num(Num{c.number, c.wide});
    case Type::String:
        s = c.text;
        break;
    }
    if (s.find_first_of(",\"\n\r") == std::string::npos) {
        return s;
    }
    std::string q = "\"";
    for (const char ch : s) {
        q += ch;
        if (ch == '"') {
            q += '"';
        }
    }
    return q + "\"";
}

std::string csv_header(const std::string& name) {
    Cell c;
    c.type = Type::String;
    c.text = name;
    return csv_field(c);
}

void json_string(std::string_view s, std::string& out) {
    static const char* hex = "0123456789abcdef";
    out += '"';
    for (const char ch : s) {
        const auto u = static_cast<unsigned char>(ch);
        switch (ch) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (u < 0x20) {
                out += "\\u00";
                out += hex[u >> 4];
                out += hex[u & 0xF];
            } else {
                out += ch;
            }
        }
    }
    out += '"';
}

void json_value(const Cell& c, std::string& out) {
    switch (c.type) {
    case Type::Null:
        out += "null";
        break;
    case Type::Bool:
        out += c.boolean ? "true" : "false";
        break;
    case Type::Number:
        out += std::isfinite(c.number) ? format_num(Num{c.number, c.wide}) : "null";
        break;
    case Type::String:
        json_string(c.text, out);
        break;
    }
}

void json_object(const std::vector<std::string>& columns, const std::vector<Cell>& row,
                 std::string& out) {
    out += '{';
    for (std::size_t c = 0; c < columns.size(); ++c) {
        if (c > 0) {
            out += ',';
        }
        json_string(columns[c], out);
        out += ':';
        json_value(row[c], out);
    }
    out += '}';
}

} // namespace

std::size_t display_width(std::string_view text) noexcept {
    std::size_t n = 0;
    for (const char ch : text) {
        n += is_continuation(static_cast<unsigned char>(ch)) ? 0 : 1;
    }
    return n;
}

bool parse_output_format(std::string_view name, OutputFormat& out) noexcept {
    if (name == "table") {
        out = OutputFormat::Table;
    } else if (name == "csv") {
        out = OutputFormat::Csv;
    } else if (name == "json") {
        out = OutputFormat::Json;
    } else if (name == "jsonl") {
        out = OutputFormat::Jsonl;
    } else {
        return false;
    }
    return true;
}

static void begin_text(const std::vector<std::string>& columns, OutputFormat format, std::string& out) {
    if (format == OutputFormat::Csv) {
        for (std::size_t c = 0; c < columns.size(); ++c) {
            out += (c > 0 ? "," : "") + csv_header(columns[c]);
        }
        out += '\n';
    } else if (format == OutputFormat::Json) {
        out += '[';
    }
}

static void row_text(const std::vector<std::string>& columns, const std::vector<Cell>& row,
              std::size_t index, OutputFormat format, std::string& out) {
    switch (format) {
    case OutputFormat::Table:
        break;
    case OutputFormat::Csv:
        for (std::size_t c = 0; c < row.size(); ++c) {
            out += (c > 0 ? "," : "") + csv_field(row[c]);
        }
        out += '\n';
        break;
    case OutputFormat::Json:
        out += index > 0 ? ",\n " : "";
        json_object(columns, row, out);
        break;
    case OutputFormat::Jsonl:
        json_object(columns, row, out);
        out += '\n';
        break;
    }
}

static void end_text(OutputFormat format, std::string& out) {
    if (format == OutputFormat::Json) {
        out += "]\n";
    }
}

std::string render(const ResultTable& t, OutputFormat format) {
    if (format == OutputFormat::Table) {
        return render_table(t);
    }
    std::string out;
    begin_text(t.columns, format, out);
    for (std::size_t r = 0; r < t.rows.size(); ++r) {
        row_text(t.columns, t.rows[r], r, format, out);
    }
    end_text(format, out);
    return out;
}

ResultWriter::ResultWriter(std::FILE* out, OutputFormat format, std::vector<std::string> columns)
    : out_(out), format_(format) {
    table_.columns = std::move(columns);
    begin_text(table_.columns, format_, buffer_);
}

void ResultWriter::add(std::vector<Cell>&& row) {
    if (format_ == OutputFormat::Table) {
        table_.rows.push_back(std::move(row)); // column widths need every row first
        return;
    }
    row_text(table_.columns, row, rows_++, format_, buffer_);
    if (buffer_.size() >= kFlushBytes) {
        flush_buffer();
    }
}

void ResultWriter::flush() {
    if (format_ == OutputFormat::Table) {
        return;
    }
    flush_buffer();
    if (std::fflush(out_) != 0) {
        throw WriteError(errno);
    }
}

void ResultWriter::finish() {
    if (format_ == OutputFormat::Table) {
        buffer_ += render_table(table_);
        table_.rows.clear();
    } else {
        end_text(format_, buffer_);
    }
    flush_buffer();
    if (std::fflush(out_) != 0 || std::ferror(out_) != 0) {
        throw WriteError(errno);
    }
}

void ResultWriter::flush_buffer() {
    if (!buffer_.empty() &&
        std::fwrite(buffer_.data(), 1, buffer_.size(), out_) != buffer_.size()) {
        throw WriteError(errno);
    }
    buffer_.clear();
}

WriteError::WriteError(int error)
    : std::runtime_error(std::string("error writing output: ") +
                         (error != 0 ? std::strerror(error) : "unknown error")),
      code_(error) {}

void write_result(const ResultTable& table, OutputFormat format, std::FILE* out) {
    ResultWriter writer(out, format, table.columns);
    for (const auto& row : table.rows) {
        writer.add(std::vector<Cell>(row));
    }
    writer.finish();
}

} // namespace vex::exec
