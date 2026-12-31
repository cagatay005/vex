#pragma once

#include "vex/query/ast.hpp"

#include <string_view>

namespace vex::query {

// Grammar (keywords are case-insensitive):
//
//   query   := SELECT ('*' | item (',' item)*) FROM string [FORMAT ident] [SCHEMA string]
//              [WHERE expr] [GROUP BY expr (',' expr)*]
//              [ORDER BY expr [ASC|DESC] (',' ...)*] [LIMIT integer]
//   item    := expr [AS ident]
//   expr    := or ; or := and (OR and)* ; and := not (AND not)*
//   not     := NOT not | cmp
//   cmp     := add [(= | != | <> | < | <= | > | >= | =~ | !~ | CONTAINS | [NOT] LIKE) add
//                   | [NOT] IN '(' expr (',' expr)* ')' | [NOT] BETWEEN add AND add
//                   | IS [NOT] NULL]
//   add     := mul (('+' | '-') mul)* ; mul := unary (('*' | '/') unary)*
//   unary   := '-' unary | primary
//   primary := number | string | TRUE | FALSE | NULL | path | agg '(' ('*' | expr) ')'
//              | '(' expr ')'
//   path    := ident ('.' ident)*      -- use `backticks` for unusual keys
//   agg     := COUNT | SUM | AVG | MIN | MAX
//
// IN and BETWEEN are not reserved: they are recognized by position, so fields
// with these names keep working.
//
// Throws QueryError on syntax errors.
Query parse(std::string_view text);

ExprPtr parse_expression(std::string_view text);

} // namespace vex::query
