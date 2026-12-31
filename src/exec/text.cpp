#include "vex/exec/text.hpp"

#include <algorithm>
#include <cstddef>

namespace vex::exec {

namespace {

bool continues(char c) noexcept { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }

// Case pairs among the two-byte characters (U+0080 - U+07FF).
std::uint32_t lower_two_byte(std::uint32_t c) noexcept {
    if ((c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3A9) ||
        (c >= 0x410 && c <= 0x42F)) {
        return c + 32;
    }
    if (c == 0x130) { // İ
        return 'i';
    }
    if (c == 0x178) { // Ÿ
        return 0xFF;
    }
    if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177)) {
        return c != 0x131 && c % 2 == 0 ? c + 1 : c;
    }
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) {
        return c % 2 == 1 ? c + 1 : c;
    }
    return c >= 0x400 && c <= 0x40F ? c + 80 : c;
}

std::uint32_t upper_two_byte(std::uint32_t c) noexcept {
    if ((c >= 0xE0 && c <= 0xFE && c != 0xF7) || (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2) ||
        (c >= 0x430 && c <= 0x44F)) {
        return c - 32;
    }
    if (c == 0x131) { // ı
        return 'I';
    }
    if (c == 0xFF) {
        return 0x178;
    }
    if (c == 0x3C2) { // final sigma
        return 0x3A3;
    }
    if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177)) {
        return c != 0x130 && c % 2 == 1 ? c - 1 : c;
    }
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) {
        return c % 2 == 0 ? c - 1 : c;
    }
    return c >= 0x450 && c <= 0x45F ? c - 80 : c;
}

template <typename TwoByte>
void convert(std::string_view text, std::string& out, char first, char last, int shift,
             TwoByte two_byte) {
    out.reserve(out.size() + text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        const auto lead = static_cast<unsigned char>(c);
        if (c >= first && c <= last) {
            out += static_cast<char>(c + shift);
        } else if (lead >= 0xC2 && lead <= 0xDF && i + 1 < text.size() && continues(text[i + 1])) {
            const std::uint32_t code =
                two_byte(((lead & 0x1Fu) << 6) | (static_cast<unsigned char>(text[i + 1]) & 0x3Fu));
            if (code < 0x80) {
                out += static_cast<char>(code);
            } else {
                out += static_cast<char>(0xC0 | (code >> 6));
                out += static_cast<char>(0x80 | (code & 0x3F));
            }
            ++i;
        } else {
            out += c;
        }
    }
}

} // namespace

void append_lower(std::string_view text, std::string& out) {
    convert(text, out, 'A', 'Z', 'a' - 'A', lower_two_byte);
}

void append_upper(std::string_view text, std::string& out) {
    convert(text, out, 'a', 'z', 'A' - 'a', upper_two_byte);
}

std::size_t count_characters(std::string_view text) noexcept {
    return static_cast<std::size_t>(
        std::count_if(text.begin(), text.end(), [](char c) { return !continues(c); }));
}

std::string_view substring(std::string_view text, std::int64_t start, std::int64_t length) noexcept {
    if (start < 0) {
        start += static_cast<std::int64_t>(count_characters(text)) + 1;
    }
    // Positions before 1 do not exist, but they use up the length.
    const std::int64_t end = start + std::max<std::int64_t>(length, 0);
    if (end <= start) {
        return {};
    }
    std::int64_t position = 0;
    std::size_t begin = text.size();
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (continues(text[i])) {
            continue;
        }
        ++position;
        if (position >= end) {
            return begin <= i ? text.substr(begin, i - begin) : std::string_view{};
        }
        if (position >= start && begin == text.size()) {
            begin = i;
        }
    }
    return text.substr(begin);
}

} // namespace vex::exec
