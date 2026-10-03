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

enum class SourceFormat { Jsonl, Lines, Binary };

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
    Contains, // pattern set when the needle is a literal, else b is evaluated
};

struct Node {
    Op op = Op::Literal;
    Cell literal;
    int index = -1;
    std::unique_ptr<Node> a;
    std::unique_ptr<Node> b;
    std::shared_ptr<const Pattern> pattern;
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

    std::vector<NodePtr> outputs; // visible columns first, then hidden sort columns
    std::vector<std::string> column_names;
    std::size_t visible_columns = 0;

    std::vector<SortKey> sort;
    std::optional<std::uint64_t> limit;
};

struct PlanOptions {
    std::string format; // overrides the FORMAT clause / file extension when set
};

// Validates and compiles a parsed query. Throws query::QueryError.
Plan make_plan(const query::Query& query, const PlanOptions& options = {});

std::string to_string(const Node& node);
std::string explain(const Plan& plan);

// Collects every node of the tree (pre-order); used by engines and tests.
void walk(const Node& node, void (*fn)(const Node&, void*), void* user);

} // namespace vex::exec
