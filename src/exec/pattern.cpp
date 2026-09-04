#include "vex/exec/pattern.hpp"

#include "vex/regex/regex.hpp"
#include "vex/simd/memmem.hpp"

namespace vex::exec {

namespace {

class RegexPattern final : public Pattern {
public:
    explicit RegexPattern(std::string_view pattern) {
        try {
            re_ = regex::Regex::compile(pattern);
        } catch (const regex::RegexError& e) {
            throw PatternError(std::string("invalid regex: ") + e.what() + " at offset " +
                               std::to_string(e.offset()));
        }
    }

    bool matches(std::string_view text) const override { return re_.search(text); }

    std::string describe() const override { return re_.describe(); }

    std::string required_substring() const override { return re_.prefilter(); }

private:
    regex::Regex re_;
};

class ContainsPattern final : public Pattern {
public:
    explicit ContainsPattern(std::string_view needle) : needle_(needle) {}

    bool matches(std::string_view text) const override {
        return simd::find_substring(text.data(), text.size(), needle_.data(), needle_.size()) !=
               nullptr;
    }

    std::string describe() const override { return "substring '" + needle_ + "'"; }

    std::string required_substring() const override { return needle_; }

private:
    std::string needle_;
};

} // namespace

std::string like_to_regex(std::string_view like) {
    std::string re = "^";
    for (const char c : like) {
        switch (c) {
        case '%':
            re += ".*";
            break;
        case '_':
            re += '.';
            break;
        case '\\':
        case '.':
        case '[':
        case ']':
        case '(':
        case ')':
        case '{':
        case '}':
        case '*':
        case '+':
        case '?':
        case '|':
        case '^':
        case '$':
            re += '\\';
            re += c;
            break;
        default:
            re += c;
        }
    }
    re += '$';
    return re;
}

std::unique_ptr<Pattern> make_regex(std::string_view pattern) {
    return std::make_unique<RegexPattern>(pattern);
}

std::unique_ptr<Pattern> make_like(std::string_view like) {
    return std::make_unique<RegexPattern>(like_to_regex(like));
}

std::unique_ptr<Pattern> make_contains(std::string_view needle) {
    return std::make_unique<ContainsPattern>(needle);
}

} // namespace vex::exec
