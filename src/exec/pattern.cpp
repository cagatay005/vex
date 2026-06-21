#include "vex/exec/pattern.hpp"

#include <regex>

namespace vex::exec {

namespace {

// Temporary backend: std::regex (ECMAScript). Replaced by vex's own engine.
class StdRegexPattern final : public Pattern {
public:
    explicit StdRegexPattern(std::string_view pattern) : source_(pattern) {
        try {
            re_ = std::regex(source_, std::regex::ECMAScript | std::regex::optimize);
        } catch (const std::regex_error& e) {
            throw PatternError(std::string("invalid regex: ") + e.what());
        }
    }

    bool matches(std::string_view text) const override {
        return std::regex_search(text.begin(), text.end(), re_);
    }

    std::string describe() const override { return "std::regex /" + source_ + "/"; }

private:
    std::string source_;
    std::regex re_;
};

class ContainsPattern final : public Pattern {
public:
    explicit ContainsPattern(std::string_view needle) : needle_(needle) {}

    bool matches(std::string_view text) const override {
        return text.find(needle_) != std::string_view::npos;
    }

    std::string describe() const override { return "substring '" + needle_ + "'"; }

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
    return std::make_unique<StdRegexPattern>(pattern);
}

std::unique_ptr<Pattern> make_like(std::string_view like) {
    return std::make_unique<StdRegexPattern>(like_to_regex(like));
}

std::unique_ptr<Pattern> make_contains(std::string_view needle) {
    return std::make_unique<ContainsPattern>(needle);
}

} // namespace vex::exec
