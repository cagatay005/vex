#pragma once

#include <stdexcept>
#include <string>
#include <string_view>

namespace vex::scan {

// Drops the UTF-8 byte order mark that Windows tools (PowerShell 5.1, Notepad) put
// at the start of a file. It is not part of the text: left in place it would make
// the first JSONL record malformed.
inline std::string_view skip_utf8_bom(std::string_view text) noexcept {
    return text.starts_with("\xEF\xBB\xBF") ? text.substr(3) : text;
}

// True if the text starts with a UTF-16 byte order mark (little or big endian; the
// little-endian one also begins the UTF-32 mark). `>` in PowerShell 5.1 writes such files.
inline bool has_utf16_bom(std::string_view text) noexcept {
    return text.starts_with("\xFF\xFE") || text.starts_with("\xFE\xFF");
}

// The text of a source without its byte order mark. vex works on UTF-8 bytes: in
// UTF-16 nothing would match and the query would quietly return a wrong answer, so
// that is an error. `name` is the file name for the message.
inline std::string_view text_content(std::string_view data, const std::string& name) {
    if (has_utf16_bom(data)) {
        throw std::runtime_error(
            "'" + name +
            "' is UTF-16 text, but vex reads UTF-8; convert it first, in PowerShell: "
            "Get-Content <file> | Set-Content -Encoding UTF8 <new file>");
    }
    return skip_utf8_bom(data);
}

} // namespace vex::scan
