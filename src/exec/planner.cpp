#include "vex/exec/plan.hpp"

#include "vex/exec/line_filter.hpp"
#include "vex/io/file_pattern.hpp"

#include "vex/query/error.hpp"

#include <algorithm>
#include <cctype>
#include <limits>

namespace vex::exec {

using query::BinaryOp;
using query::Expr;
using query::ExprKind;
using query::QueryError;

const char* format_name(SourceFormat format) noexcept {
    switch (format) {
    case SourceFormat::Jsonl:
        return "jsonl";
    case SourceFormat::Lines:
        return "lines";
    case SourceFormat::Binary:
        return "binary";
    case SourceFormat::Csv:
        return "csv";
    case SourceFormat::Tsv:
        return "tsv";
    }
    return "?";
}

namespace {

std::string lower(std::string s) {
    for (auto& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool ends_with(const std::string& s, std::string_view suffix) {
    return s.size() >= suffix.size() &&
           lower(s.substr(s.size() - suffix.size())) == suffix;
}

SourceFormat resolve_format(const query::Query& q, const PlanOptions& options) {
    const std::string name = !options.format.empty() ? lower(options.format) : q.format;
    if (!name.empty()) {
        if (name == "jsonl" || name == "json" || name == "ndjson") {
            return SourceFormat::Jsonl;
        }
        if (name == "lines" || name == "text" || name == "log") {
            return SourceFormat::Lines;
        }
        if (name == "binary" || name == "bin") {
            return SourceFormat::Binary;
        }
        if (name == "csv") {
            return SourceFormat::Csv;
        }
        if (name == "tsv") {
            return SourceFormat::Tsv;
        }
        throw QueryError("unknown format '" + name + "' (use jsonl, csv, tsv, lines or binary)", 0);
    }
    if (is_standard_input(q.source)) {
        return q.schema.empty() ? SourceFormat::Jsonl : SourceFormat::Binary;
    }
    if (ends_with(q.source, ".jsonl") || ends_with(q.source, ".ndjson") ||
        ends_with(q.source, ".json")) {
        return SourceFormat::Jsonl;
    }
    if (ends_with(q.source, ".csv")) {
        return SourceFormat::Csv;
    }
    if (ends_with(q.source, ".tsv")) {
        return SourceFormat::Tsv;
    }
    if (ends_with(q.source, ".bin") || !q.schema.empty()) {
        return SourceFormat::Binary;
    }
    return SourceFormat::Lines;
}

NodePtr make_node(Op op) {
    auto n = std::make_unique<Node>();
    n->op = op;
    return n;
}

Op binary_to_op(BinaryOp op) {
    switch (op) {
    case BinaryOp::Add:
        return Op::Add;
    case BinaryOp::Sub:
        return Op::Sub;
    case BinaryOp::Mul:
        return Op::Mul;
    case BinaryOp::Div:
        return Op::Div;
    case BinaryOp::Eq:
        return Op::Eq;
    case BinaryOp::Ne:
        return Op::Ne;
    case BinaryOp::Lt:
        return Op::Lt;
    case BinaryOp::Le:
        return Op::Le;
    case BinaryOp::Gt:
        return Op::Gt;
    case BinaryOp::Ge:
        return Op::Ge;
    case BinaryOp::And:
        return Op::And;
    case BinaryOp::Or:
        return Op::Or;
    case BinaryOp::Match:
        return Op::Match;
    case BinaryOp::NotMatch:
        return Op::NotMatch;
    case BinaryOp::Contains:
        return Op::Contains;
    case BinaryOp::Like:
        return Op::Like;
    }
    return Op::Eq;
}

query::ExprPtr make_field_expr(const std::vector<std::string>& path) {
    return query::make_field(path);
}

const Expr* find_aggregate(const Expr& e) {
    if (e.kind == ExprKind::Aggregate) {
        return &e;
    }
    if (e.lhs) {
        if (const Expr* found = find_aggregate(*e.lhs)) {
            return found;
        }
    }
    for (const auto& item : e.list) {
        if (const Expr* found = find_aggregate(*item)) {
            return found;
        }
    }
    return e.rhs ? find_aggregate(*e.rhs) : nullptr;
}

class Planner {
public:
    Planner(const query::Query& q, const PlanOptions& options) : q_(q), columns_(options.columns) {
        plan_.source = q.source;
        plan_.format = resolve_format(q, options);
        if (plan_.format == SourceFormat::Binary) {
            const std::string schema_path = q.schema.empty() ? q.source + ".schema" : q.schema;
            try {
                plan_.schema = load_schema(schema_path);
            } catch (const SchemaError& e) {
                if (q.schema.empty() &&
                    (io::has_wildcard(q.source) || is_standard_input(q.source))) {
                    throw QueryError("binary data from a file pattern or standard input needs an explicit schema: "
                                     "FROM '...' SCHEMA 'path'",
                                     0);
                }
                throw QueryError(e.what(), 0);
            }
        }
    }

    Plan run() {
        if (q_.where) {
            if (const Expr* agg = find_aggregate(*q_.where)) {
                throw QueryError("aggregates are not allowed in WHERE", agg->offset);
            }
            plan_.where = compile_row(*q_.where);
        }

        plan_.aggregate = !q_.group_by.empty() || q_.having != nullptr;
        for (const auto& item : q_.select) {
            plan_.aggregate = plan_.aggregate || query::contains_aggregate(*item.expr);
        }
        for (const auto& item : q_.order_by) {
            plan_.aggregate = plan_.aggregate || query::contains_aggregate(*item.expr);
        }
        if (plan_.aggregate && q_.select_star) {
            throw QueryError("SELECT * cannot be combined with GROUP BY, HAVING or aggregates", 7);
        }

        for (const auto& key : q_.group_by) {
            if (const Expr* agg = find_aggregate(*key)) {
                throw QueryError("aggregates are not allowed in GROUP BY", agg->offset);
            }
            plan_.group_keys.push_back(compile_row(*key));
            group_texts_.push_back(query::to_string(*key));
        }

        if (q_.select_star) {
            add_star_columns();
        } else {
            for (const auto& item : q_.select) {
                plan_.outputs.push_back(compile_output(*item.expr));
                plan_.column_names.push_back(query::display_name(item));
                select_texts_.push_back(query::to_string(*item.expr));
            }
        }
        plan_.visible_columns = plan_.outputs.size();
        if (q_.having) {
            aliases_visible_ = true;
            plan_.having = compile_post(*q_.having);
            aliases_visible_ = false;
        }
        if (q_.distinct) {
            plan_distinct();
        }

        for (const auto& item : q_.order_by) {
            plan_.sort.push_back({resolve_order_column(*item.expr), item.descending});
        }
        plan_.offset = q_.offset;
        if (q_.limit) {
            const std::uint64_t most = std::numeric_limits<std::uint64_t>::max();
            plan_.limit = *q_.limit == 0                     ? 0
                          : *q_.limit > most - q_.offset ? most
                                                             : *q_.limit + q_.offset;
        }
        return std::move(plan_);
    }

private:
    void plan_distinct() {
        if (plan_.aggregate) {
            plan_.distinct = true; // compare the finished rows
            return;
        }
        plan_.aggregate = true;
        for (std::size_t i = 0; i < plan_.outputs.size(); ++i) {
            plan_.group_keys.push_back(std::move(plan_.outputs[i]));
            plan_.outputs[i] = make_node(Op::GroupKey);
            plan_.outputs[i]->index = static_cast<int>(i);
        }
    }

    void add_star_columns() {
        if (plan_.format == SourceFormat::Binary) {
            for (const auto& f : plan_.schema.fields) {
                plan_.outputs.push_back(field_node({f.name}, 0));
                plan_.column_names.push_back(f.name);
                select_texts_.push_back(f.name);
            }
            return;
        }
        if (is_csv(plan_.format)) {
            if (!columns_) {
                throw QueryError("SELECT * needs the CSV header, which is not available here", 7);
            }
            if (columns_->empty()) {
                throw QueryError("the CSV source is empty: it has no header", 7);
            }
            for (const auto& name : *columns_) {
                plan_.outputs.push_back(field_node({name}, 7));
                plan_.column_names.push_back(name);
                select_texts_.push_back(query::to_string(*make_field_expr({name})));
            }
            return;
        }
        plan_.outputs.push_back(make_node(Op::RawLine));
        plan_.column_names.push_back("_line");
        select_texts_.push_back("_line");
    }

    std::size_t resolve_order_column(const Expr& e) {
        if (e.kind == ExprKind::Field && e.path.size() == 1) {
            for (std::size_t i = 0; i < q_.select.size(); ++i) {
                if (q_.select[i].alias == e.path[0]) {
                    return i;
                }
            }
        }
        if (e.kind == ExprKind::Literal && e.literal.kind == query::LiteralKind::Number) {
            const double v = e.literal.number;
            if (v >= 1 && v <= static_cast<double>(plan_.visible_columns) && v == static_cast<std::size_t>(v)) {
                return static_cast<std::size_t>(v) - 1;
            }
            throw QueryError("ORDER BY position out of range", e.offset);
        }
        const std::string text = query::to_string(e);
        for (std::size_t i = 0; i < select_texts_.size(); ++i) {
            if (select_texts_[i] == text) {
                return i;
            }
        }
        if (q_.distinct) {
            // A hidden column could differ between rows that count as equal.
            throw QueryError("with SELECT DISTINCT, ORDER BY must use a selected column", e.offset);
        }
        plan_.outputs.push_back(compile_output(e));
        plan_.column_names.push_back(text);
        select_texts_.push_back(text);
        return plan_.outputs.size() - 1;
    }

    NodePtr compile_output(const Expr& e) { return plan_.aggregate ? compile_post(e) : compile_row(e); }

    std::size_t field_slot(const std::vector<std::string>& path) {
        for (std::size_t i = 0; i < plan_.fields.size(); ++i) {
            if (plan_.fields[i] == path) {
                return i;
            }
        }
        plan_.fields.push_back(path);
        std::string name;
        for (std::size_t i = 0; i < path.size(); ++i) {
            name += (i > 0 ? "." : "") + path[i];
        }
        plan_.field_names.push_back(name);
        return plan_.fields.size() - 1;
    }

    NodePtr csv_node(const std::vector<std::string>& path, std::size_t offset) {
        std::string name; // CSV has no nesting: `user.name` is a column with that name
        for (const auto& part : path) {
            name += (name.empty() ? "" : ".") + part;
        }
        const bool known =
            columns_ && std::find(columns_->begin(), columns_->end(), name) != columns_->end();
        if (name == "_line" && !known) {
            return make_node(Op::RawLine);
        }
        if (columns_ && !known) {
            std::string message = "column '" + name + "' is not in the CSV header";
            constexpr std::size_t kShown = 20;
            for (std::size_t i = 0; i < std::min(columns_->size(), kShown); ++i) {
                message += (i == 0 ? " (" : ", ") + (*columns_)[i];
            }
            if (!columns_->empty()) {
                message += columns_->size() > kShown ? ", ...)" : ")";
            }
            throw QueryError(message, offset);
        }
        auto n = make_node(Op::Field);
        n->index = static_cast<int>(field_slot({name}));
        return n;
    }

    NodePtr field_node(const std::vector<std::string>& path, std::size_t offset) {
        if (is_csv(plan_.format)) {
            return csv_node(path, offset);
        }
        if (path.size() == 1 && path[0] == "_line" && plan_.format != SourceFormat::Binary) {
            return make_node(Op::RawLine);
        }
        if (plan_.format == SourceFormat::Binary) {
            if (path.size() != 1 || schema_index(plan_.schema, path[0]) < 0) {
                throw QueryError("field '" + query::to_string(*make_field_expr(path)) +
                                     "' is not in the binary schema",
                                 offset);
            }
        }
        if (plan_.format == SourceFormat::Lines) {
            if (path.size() == 1 && path[0] == "line") {
                return make_node(Op::RawLine);
            }
            throw QueryError("lines format has only the field 'line'", offset);
        }
        auto n = make_node(Op::Field);
        n->index = static_cast<int>(field_slot(path));
        return n;
    }

    NodePtr literal_node(const query::Literal& lit) {
        auto n = make_node(Op::Literal);
        switch (lit.kind) {
        case query::LiteralKind::Null:
            n->literal.type = Type::Null;
            break;
        case query::LiteralKind::Bool:
            n->literal.type = Type::Bool;
            n->literal.boolean = lit.boolean;
            break;
        case query::LiteralKind::Number:
            n->literal.type = Type::Number;
            n->literal.number = lit.number;
            n->literal.wide = lit.wide;
            break;
        case query::LiteralKind::String:
            n->literal.type = Type::String;
            n->literal.text = lit.text;
            break;
        }
        return n;
    }

    // Row context: fields allowed, aggregates not.
    NodePtr compile_row(const Expr& e) { return compile(e, false); }

    // Aggregate output context: group keys and aggregates allowed, bare fields not.
    NodePtr compile_post(const Expr& e) { return compile(e, true); }

    // HAVING may name a selected column: ... COUNT(*) AS n ... HAVING n > 10
    const Expr* find_alias(const Expr& e) const {
        if (aliases_visible_ && e.path.size() == 1) {
            for (const auto& item : q_.select) {
                if (item.alias == e.path[0]) {
                    return item.expr.get();
                }
            }
        }
        return nullptr;
    }

    NodePtr compile(const Expr& e, bool post) {
        if (post) {
            const std::string text = query::to_string(e);
            for (std::size_t i = 0; i < group_texts_.size(); ++i) {
                if (group_texts_[i] == text) {
                    auto n = make_node(Op::GroupKey);
                    n->index = static_cast<int>(i);
                    return n;
                }
            }
        }
        switch (e.kind) {
        case ExprKind::Literal:
            return literal_node(e.literal);
        case ExprKind::Field:
            if (post) {
                if (const Expr* selected = find_alias(e)) {
                    aliases_visible_ = false; // names inside it are fields again
                    NodePtr n = compile_post(*selected);
                    aliases_visible_ = true;
                    return n;
                }
                throw QueryError("field '" + e.field_name() +
                                     "' must appear in GROUP BY or inside an aggregate",
                                 e.offset);
            }
            return field_node(e.path, e.offset);
        case ExprKind::Aggregate:
            if (!post) {
                throw QueryError("aggregate not allowed here", e.offset);
            }
            return aggregate_node(e);
        case ExprKind::Unary: {
            Op op = Op::Not;
            switch (e.unary_op) {
            case query::UnaryOp::Not:
                op = Op::Not;
                break;
            case query::UnaryOp::Negate:
                op = Op::Negate;
                break;
            case query::UnaryOp::IsNull:
                op = Op::IsNull;
                break;
            case query::UnaryOp::IsNotNull:
                op = Op::IsNotNull;
                break;
            }
            auto n = make_node(op);
            n->a = compile(*e.lhs, post);
            return n;
        }
        case ExprKind::Binary:
            return binary_node(e, post);
        case ExprKind::In:
            return in_node(e, post);
        case ExprKind::Between:
            return between_node(e, post);
        case ExprKind::Call: {
            auto n = make_node(Op::Call);
            n->function = e.function;
            for (const auto& argument : e.list) {
                n->list.push_back(compile(*argument, post));
            }
            return n;
        }
        }
        throw QueryError("unsupported expression", e.offset);
    }

    static NodePtr pair_node(Op op, NodePtr a, NodePtr b) {
        auto n = make_node(op);
        n->a = std::move(a);
        n->b = std::move(b);
        return n;
    }

    NodePtr in_node(const Expr& e, bool post) {
        if (e.list.size() == 1) { // plain equality can use the line prefilter
            return pair_node(Op::Eq, compile(*e.lhs, post), compile(*e.list[0], post));
        }
        auto n = make_node(Op::In);
        n->a = compile(*e.lhs, post);
        const bool literals = std::all_of(e.list.begin(), e.list.end(), [](const auto& item) {
            return item->kind == ExprKind::Literal;
        });
        if (!literals) {
            for (const auto& item : e.list) {
                n->list.push_back(compile(*item, post));
            }
            return n;
        }
        auto set = std::make_shared<InSet>();
        for (const auto& item : e.list) {
            set->add(literal_node(item->literal)->literal.view());
        }
        set->finish();
        n->set = std::move(set);
        return n;
    }

    NodePtr between_node(const Expr& e, bool post) {
        if (e.lhs->kind == ExprKind::Field) { // two comparisons can use the AVX2 kernels
            return pair_node(
                Op::And, pair_node(Op::Ge, compile(*e.lhs, post), compile(*e.list[0], post)),
                pair_node(Op::Le, compile(*e.lhs, post), compile(*e.list[1], post)));
        }
        // Anything larger is evaluated once: duplicating it would double the plan
        // with every level of nesting.
        auto n = make_node(Op::Between);
        n->a = compile(*e.lhs, post);
        n->list.push_back(compile(*e.list[0], post));
        n->list.push_back(compile(*e.list[1], post));
        return n;
    }

    NodePtr binary_node(const Expr& e, bool post) {
        auto n = make_node(binary_to_op(e.binary_op));
        n->a = compile(*e.lhs, post);
        const bool pattern_op = n->op == Op::Match || n->op == Op::NotMatch || n->op == Op::Like;
        const bool literal_rhs = e.rhs->kind == ExprKind::Literal &&
                                 e.rhs->literal.kind == query::LiteralKind::String;
        if (pattern_op) {
            if (!literal_rhs) {
                throw QueryError(std::string("right side of ") + query::binary_op_name(e.binary_op) +
                                     " must be a string literal",
                                 e.rhs->offset);
            }
            try {
                n->pattern = n->op == Op::Like ? make_like(e.rhs->literal.text)
                                               : make_regex(e.rhs->literal.text);
            } catch (const PatternError& err) {
                throw QueryError(err.what(), e.rhs->offset);
            }
            return n;
        }
        if (n->op == Op::Contains && literal_rhs) {
            n->pattern = make_contains(e.rhs->literal.text);
            return n;
        }
        n->b = compile(*e.rhs, post);
        return n;
    }

    NodePtr aggregate_node(const Expr& e) {
        const std::string text = query::to_string(e);
        std::size_t index = plan_.aggs.size();
        for (std::size_t i = 0; i < plan_.aggs.size(); ++i) {
            if (plan_.aggs[i].text == text) {
                index = i;
                break;
            }
        }
        if (index == plan_.aggs.size()) {
            AggSpec spec;
            spec.func = e.func;
            spec.text = text;
            if (e.lhs) {
                spec.arg = compile_row(*e.lhs);
            }
            plan_.aggs.push_back(std::move(spec));
        }
        auto n = make_node(Op::AggResult);
        n->index = static_cast<int>(index);
        return n;
    }

    const query::Query& q_;
    const std::optional<std::vector<std::string>>& columns_;
    Plan plan_;
    std::vector<std::string> group_texts_;
    std::vector<std::string> select_texts_;
    bool aliases_visible_ = false; // while compiling HAVING
};

const char* op_symbol(Op op) {
    switch (op) {
    case Op::Add:
        return "+";
    case Op::Sub:
        return "-";
    case Op::Mul:
        return "*";
    case Op::Div:
        return "/";
    case Op::Eq:
        return "=";
    case Op::Ne:
        return "!=";
    case Op::Lt:
        return "<";
    case Op::Le:
        return "<=";
    case Op::Gt:
        return ">";
    case Op::Ge:
        return ">=";
    case Op::And:
        return "AND";
    case Op::Or:
        return "OR";
    case Op::Match:
        return "=~";
    case Op::NotMatch:
        return "!~";
    case Op::Like:
        return "LIKE";
    case Op::Contains:
        return "CONTAINS";
    default:
        return "?";
    }
}

} // namespace

std::string to_string(const Node& n) {
    switch (n.op) {
    case Op::Literal:
        if (n.literal.type == Type::String) {
            return "'" + n.literal.text + "'";
        }
        if (n.literal.type == Type::Number) {
            return format_num(n.literal.num());
        }
        if (n.literal.type == Type::Bool) {
            return n.literal.boolean ? "TRUE" : "FALSE";
        }
        return "NULL";
    case Op::Field:
        return "$" + std::to_string(n.index);
    case Op::RawLine:
        return "_line";
    case Op::GroupKey:
        return "key" + std::to_string(n.index);
    case Op::AggResult:
        return "agg" + std::to_string(n.index);
    case Op::Not:
        return "(NOT " + to_string(*n.a) + ")";
    case Op::Negate:
        return "(-" + to_string(*n.a) + ")";
    case Op::IsNull:
        return "(" + to_string(*n.a) + " IS NULL)";
    case Op::IsNotNull:
        return "(" + to_string(*n.a) + " IS NOT NULL)";
    case Op::In: {
        std::string out = "(" + to_string(*n.a) + " IN ";
        if (n.set) {
            return out + "[" + std::to_string(n.set->size) + " literals])";
        }
        for (std::size_t i = 0; i < n.list.size(); ++i) {
            out += (i > 0 ? ", " : "(") + to_string(*n.list[i]);
        }
        return out + "))";
    }
    case Op::Call: {
        std::string out = std::string(query::function_name(n.function)) + "(";
        for (std::size_t i = 0; i < n.list.size(); ++i) {
            out += (i > 0 ? ", " : "") + to_string(*n.list[i]);
        }
        return out + ")";
    }
    case Op::Between:
        return "(" + to_string(*n.a) + " BETWEEN " + to_string(*n.list[0]) + " AND " +
               to_string(*n.list[1]) + ")";
    default:
        break;
    }
    const std::string rhs = n.pattern ? "[" + n.pattern->describe() + "]" : to_string(*n.b);
    return "(" + to_string(*n.a) + " " + op_symbol(n.op) + " " + rhs + ")";
}

void walk(const Node& node, void (*fn)(const Node&, void*), void* user) {
    fn(node, user);
    if (node.a) {
        walk(*node.a, fn, user);
    }
    if (node.b) {
        walk(*node.b, fn, user);
    }
    for (const auto& item : node.list) {
        walk(*item, fn, user);
    }
}

SourceFormat source_format(const query::Query& query, const PlanOptions& options) {
    return resolve_format(query, options);
}

Plan make_plan(const query::Query& query, const PlanOptions& options) {
    return Planner(query, options).run();
}

std::string explain(const Plan& plan) {
    std::string out;
    out += "source:     '" + plan.source + "' (" + format_name(plan.format) + ")\n";
    if (plan.format == SourceFormat::Binary) {
        out += "schema:     " + std::to_string(plan.schema.fields.size()) + " fields, " +
               std::to_string(plan.schema.record_size) + " bytes per record\n";
    }
    if (!plan.fields.empty()) {
        out += "fields:     ";
        for (std::size_t i = 0; i < plan.field_names.size(); ++i) {
            out += (i > 0 ? ", " : "") + std::string("$") + std::to_string(i) + "=" +
                   plan.field_names[i];
        }
        out += "\n";
    }
    if (plan.where) {
        out += "filter:     " + to_string(*plan.where) + "\n";
        const LineFilter lf = make_line_filter(plan);
        if (!lf.empty()) {
            out += "prefilter:  lines must contain " + describe(lf) + " (vector engine)\n";
        }
    }
    if (plan.aggregate) {
        out += "group by:   ";
        if (plan.group_keys.empty()) {
            out += "(single group)";
        }
        for (std::size_t i = 0; i < plan.group_keys.size(); ++i) {
            out += (i > 0 ? ", " : "") + std::string("key") + std::to_string(i) + "=" +
                   to_string(*plan.group_keys[i]);
        }
        out += "\n";
        for (std::size_t i = 0; i < plan.aggs.size(); ++i) {
            out += "aggregate:  agg" + std::to_string(i) + "=" + plan.aggs[i].text + "\n";
        }
        if (plan.having) {
            out += "having:     " + to_string(*plan.having) + "\n";
        }
        if (plan.distinct) {
            out += "distinct:   drop repeated rows\n";
        }
    }
    for (std::size_t i = 0; i < plan.outputs.size(); ++i) {
        out += (i < plan.visible_columns ? "column:     " : "hidden:     ") +
               plan.column_names[i] + " <- " + to_string(*plan.outputs[i]) + "\n";
    }
    for (const auto& key : plan.sort) {
        out += "order by:   " + plan.column_names[key.column] + (key.descending ? " DESC" : " ASC") +
               "\n";
    }
    if (plan.limit) {
        out += "limit:      " + std::to_string(*plan.limit - std::min(*plan.limit, plan.offset)) + "\n";
    }
    if (plan.offset > 0) {
        out += "offset:     " + std::to_string(plan.offset) + "\n";
    }
    return out;
}

} // namespace vex::exec
