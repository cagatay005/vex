#pragma once

#include <string_view>

namespace vex::scan {

// Drops the UTF-8 byte order mark that Windows tools (PowerShell 5.1, Notepad) put
// at the start of a file. It is not part of the text: left in place it would make
// the first JSONL record malformed.
inline std::string_view skip_utf8_bom(std::string_view text) noexcept {
    return text.starts_with("\xEF\xBB\xBF") ? text.substr(3) : text;
}

} // namespace vex::scan
