#pragma once

#include "vex/json/extract.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// CSV as in RFC 4180, with any delimiter:
//  * a field that starts with '"' runs to the closing '"'; "" inside it is one quote,
//    and it may contain delimiters and newlines
//  * a quote elsewhere is an ordinary character
//  * records end with \n or \r\n
//
// Where records end depends only on the text from the previous record end, never on how
// the input was cut, so results do not depend on the number of threads. To keep one
// stray quote from swallowing the rest of a file, a quoted field may be at most
// kMaxQuoted bytes long; if its end is not found by then, the record is malformed and
// ends at the next newline.
namespace vex::csv {

inline constexpr std::size_t kMaxQuoted = std::size_t{1} << 20;

struct Header {
    std::vector<std::string> columns; // unique, never empty names
    char delimiter = ',';
    std::size_t length = 0; // bytes up to the first data record
};

// Reads the first non-empty record. The delimiter is the most frequent one of
// , ; tab | outside quotes, unless `delimiter` gives it. A column without a name is
// called column<N>, and a repeated name gets a suffix: x, x_2. Returns false if the
// header is not complete yet; with `at_end` it always succeeds.
bool read_header(std::string_view text, bool at_end, char delimiter, Header& out);

// Walks the records of `text`, which must start at a record. A record excludes its
// line ending.
class RecordReader {
public:
    RecordReader(std::string_view text, char delimiter) noexcept
        : pos_(text.data()), end_(text.data() + text.size()), quote_(nullptr),
          delimiter_(delimiter) {}

    bool next(std::string_view& record) noexcept;

private:
    const char* pos_;
    const char* end_;
    const char* quote_; // next '"' at or after pos_ (end_ if none); null = not searched
    char delimiter_;
};

// Splits `text` into at most `parts` pieces that end at record ends.
std::vector<std::string_view> split(std::string_view text, char delimiter, std::size_t parts);

// Length of the records at the start of `text` that are complete whatever follows.
std::size_t complete_length(std::string_view text, char delimiter) noexcept;

struct RawField {
    std::string_view text; // without the enclosing quotes, "" not yet decoded
    bool present = false;
    bool quoted = false;
    bool escaped = false; // contains ""
};

// Finds chosen columns of a record. The whole record is checked: one with a different
// number of fields than the header, or with text after a closing quote, is malformed.
class Extractor {
public:
    // wanted[i] is the column of out[i], or -1 if the file does not have it.
    Extractor(const std::vector<int>& wanted, std::size_t columns, char delimiter);

    json::LineStatus extract(std::string_view record, std::vector<RawField>& out) const;

private:
    std::vector<int> target_; // column -> index in `out`, or -1
    std::size_t wanted_;
    char delimiter_;
};

// Decodes "" to " and appends to `out`.
void unescape(std::string_view text, std::string& out);

} // namespace vex::csv
