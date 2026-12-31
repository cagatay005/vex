#pragma once

#include "vex/exec/pattern.hpp"
#include "vex/exec/schema.hpp"
#include "vex/exec/value.hpp"
#include "vex/query/ast.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace vex::exec {

enum class SourceFormat { Jsonl, Lines, Binary, Csv, Tsv };

inline bool is_csv(SourceFormat format) noexcept {
    return format == SourceFormat::Csv || format == SourceFormat::Tsv;
}

const char* format_name(SourceFormat format) noexcept;

enum class Op : std::uint8_t {
    Literal,
    Field,     // index = field slot
    RawLine,   // the whole input line
    GroupKey,  // index = GROUP BY position (aggregate outputs only)
    AggResult, // index = aggregate position (aggregate outputs only)
    Not,
    Negate,
    IsNull,
    IsNotNull,
    Add,
    Sub,
    Mul,
    Div,
    Eq,
    Ne,
    Lt,
    Le,
    Gt,
    Ge,
    And,
    Or,
    Match,    // pattern: regex
    NotMatch, // pattern: regex
    Like,     // pattern: anchored regex
    In,       // a IN (...): `set` when every candidate is a literal, else `list`
    Between,  // a BETWEEN list[0] AND list[1]
    Call,     // function(list...)
    Contains, // pattern set when the needle is a literal, else b is evaluated
};

// The literals of an IN list, split by how they compare (see vex::exec::compare) and
// sorted, so that testing a value takes a few binary searches however long the list is.
struct InSet {
    std::vector<Num> numbers;         // number literals: equal numbers and numeric strings
    std::vector<Num> numeric_strings; // values of string literals like '500': equal numbers
    std::vector<std::string> strings; // every string literal: equal strings
    bool has_true = false;
    bool has_false = false;
    bool has_null = false; // makes "not found" unknown
    std::size_t size = 0;  // literals in the list, for explain

    void add(const Value& literal);
    void finish(); // sorts; call once after the last add
    // Same result as value = l1 OR value = l2 OR ...
    Truth contains(const Value& value) const noexcept;
};

struct Node {
    Op op = Op::Literal;
    Cell literal;
    int index = -1;
    std::unique_ptr<Node> a;
    std::unique_ptr<Node> b;
    std::shared_ptr<const Pattern> pattern;
    std::vector<std::unique_ptr<Node>> list;
    std::shared_ptr<const InSet> set;
    query::Function function = query::Function::Lower; // Call
};
using NodePtr = std::unique_ptr<Node>;

struct AggSpec {
    query::AggregateFunc func = query::AggregateFunc::Count;
    NodePtr arg; // null for COUNT(*)
    std::string text;
};

struct SortKey {
    std::size_t column = 0;
    bool descending = false;
};

struct Plan {
    std::string source;
    SourceFormat format = SourceFormat::Jsonl;
    BinarySchema schema; // binary sources only

    // Field slots read from each record (for binary sources: schema field names).
    std::vector<std::vector<std::string>> fields;
    std::vector<std::string> field_names;

    NodePtr where; // may be null

    bool aggregate = false;
    std::vector<NodePtr> group_keys;
    std::vector<AggSpec> aggs;
    NodePtr having; // filters aggregate rows; may be null
    // Drop repeated aggregate rows. SELECT DISTINCT without aggregates is planned as
    // GROUP BY over the selected columns instead and leaves this false.
    bool distinct = false;

    std::vector<NodePtr> outputs; // visible columns first, then hidden sort columns
    std::vector<std::string> column_names;
    std::size_t visible_columns = 0;

    std::vector<SortKey> sort;
    // Rows needed, including the `offset` first ones, which are dropped at the end.
    std::optional<std::uint64_t> limit;
    std::uint64_t offset = 0;
};

struct PlanOptions {
    std::string format; // overrides the FORMAT clause / file extension when set
    // CSV sources: the column names (see csv_columns). They are needed for SELECT * and
    // to report unknown columns; without them any column name is accepted.
    std::optional<std::vector<std::string>> columns;
};

// FROM '-' reads standard input. Its format is JSONL unless FORMAT says otherwise.
inline bool is_standard_input(const std::string& source) { return source == "-"; }

// The format a query reads its source as. Throws query::QueryError.
SourceFormat source_format(const query::Query& query, const PlanOptions& options = {});

// Validates and compiles a parsed query. Throws query::QueryError.
Plan make_plan(const query::Query& query, const PlanOptions& options = {});

std::string to_string(const Node& node);
std::string explain(const Plan& plan);

// Collects every node of the tree (pre-order); used by engines and tests.
void walk(const Node& node, void (*fn)(const Node&, void*), void* user);

} // namespace vex::exec
