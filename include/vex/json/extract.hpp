#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace vex::json {

enum class ValueType : std::uint8_t { Missing, Null, Bool, Number, String, Object, Array };

const char* value_type_name(ValueType type) noexcept;

// A value located inside the line; nothing is copied or decoded.
//   String: contents between the quotes, still escaped (see `escaped`)
//   Number: the number's text
//   Bool:   "true" or "false"
//   Object/Array: the whole span including brackets
struct RawValue {
    ValueType type = ValueType::Missing;
    bool escaped = false;
    std::string_view raw;
};

enum class LineStatus { Ok, Empty, Malformed };

// Compiled set of wanted field paths, e.g. {"level"}, {"http", "status"}.
// Slot i of the extraction output corresponds to paths[i].
class FieldSet {
public:
    explicit FieldSet(const std::vector<std::vector<std::string>>& paths);

    std::size_t size() const noexcept { return slot_count_; }

    struct Node {
        std::string name;
        int slot = -1; // >= 0 if a wanted path ends here
        std::vector<std::uint32_t> children;
    };
    const std::vector<Node>& nodes() const noexcept { return nodes_; }

private:
    std::vector<Node> nodes_; // nodes_[0] is the root (top-level object)
    std::size_t slot_count_ = 0;
};

// Lazily extracts the wanted fields from one JSON object per line. Only the parts
// of the line needed to reach the wanted keys are scanned; parsing stops as soon as
// every wanted field was found. Unrelated values are skipped with SIMD scans and
// are not validated.
class Extractor {
public:
    explicit Extractor(const FieldSet& fields);

    // `out` must have room for fields.size() values; missing fields stay Missing.
    LineStatus extract(std::string_view line, RawValue* out);

private:
    const FieldSet& fields_;
    std::string key_scratch_;
};

// Decodes JSON string escapes (\" \\ \/ \b \f \n \r \t \uXXXX incl. surrogate pairs).
// Returns false on an invalid escape.
bool unescape(std::string_view escaped, std::string& out);

// Parses a JSON number. Uses an exact fast path for short decimals and falls back
// to std::from_chars. Returns false if the text is not a complete number.
bool parse_number(std::string_view text, double& out) noexcept;

// Exact value of a JSON number whose value is an integer of magnitude below 2^64
// ("18446744073709551615", "-12", "1.5e3", "2000e-1"). Returns false for other
// numbers (fractions, larger magnitudes) and for text that is not a JSON number.
bool parse_integer(std::string_view text, bool& negative, std::uint64_t& magnitude) noexcept;

// Scanning primitives (exposed for tests). Both return `end` when nothing is found.
namespace scan {
// Next '"' or '\\'.
const char* quote_or_backslash(const char* p, const char* end) noexcept;
// Next '"', '{', '}', '[' or ']'.
const char* structural(const char* p, const char* end) noexcept;

const char* quote_or_backslash_scalar(const char* p, const char* end) noexcept;
const char* structural_scalar(const char* p, const char* end) noexcept;
const char* quote_or_backslash_avx2(const char* p, const char* end) noexcept;
const char* structural_avx2(const char* p, const char* end) noexcept;
} // namespace scan

} // namespace vex::json
