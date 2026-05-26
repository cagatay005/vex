#pragma once

#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>

namespace vex::query {

// Error tied to a byte offset in the query text.
class QueryError : public std::runtime_error {
public:
    QueryError(const std::string& message, std::size_t offset)
        : std::runtime_error(message), offset_(offset) {}

    std::size_t offset() const noexcept { return offset_; }

private:
    std::size_t offset_;
};

// Renders the error with the offending line and a caret under the offset:
//
//   error: expected FROM
//     SELECT level WHER x
//                  ^
std::string format_error(std::string_view query, const QueryError& error);

} // namespace vex::query
