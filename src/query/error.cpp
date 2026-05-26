#include "vex/query/error.hpp"

namespace vex::query {

std::string format_error(std::string_view query, const QueryError& error) {
    const std::size_t offset = error.offset() < query.size() ? error.offset() : query.size();

    std::size_t line_start = 0;
    if (offset > 0) {
        const std::size_t nl = query.rfind('\n', offset - 1);
        line_start = nl == std::string_view::npos ? 0 : nl + 1;
    }
    std::size_t line_end = query.find('\n', offset);
    if (line_end == std::string_view::npos) {
        line_end = query.size();
    }

    std::string out = "error: ";
    out += error.what();
    out += "\n  ";
    out += query.substr(line_start, line_end - line_start);
    out += "\n  ";
    for (std::size_t i = line_start; i < offset; ++i) {
        out += query[i] == '\t' ? '\t' : ' ';
    }
    out += "^\n";
    return out;
}

} // namespace vex::query
