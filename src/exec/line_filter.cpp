#include "vex/exec/line_filter.hpp"

#include "vex/json/extract.hpp"
#include "vex/simd/memmem.hpp"

#include <cstring>

namespace vex::exec {

namespace {

void conjuncts(const Node& n, std::vector<const Node*>& out) {
    if (n.op == Op::And) {
        conjuncts(*n.a, out);
        conjuncts(*n.b, out);
    } else {
        out.push_back(&n);
    }
}

// A field holding a number, bool or null is compared through its text form; such
// text only has these characters (plus the letters of true/false/null, handled by
// the verbatim argument). A literal containing anything else can only be matched
// by a string, object or array value, all of which appear verbatim in the line.
bool number_like(std::string_view s) {
    for (const char c : s) {
        const bool numeric = (c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' ||
                             c == 'e' || c == 'E';
        if (!numeric) {
            return false;
        }
    }
    return true;
}

void add(LineFilter& f, const Node& subject, std::string literal, bool csv) {
    if (literal.empty()) {
        return;
    }
    if (csv && subject.op == Op::Field) {
        // A quoted CSV field differs from its value only where "" stands for ". Text
        // without a quote therefore appears verbatim in the record, always.
        if (!number_like(literal) && literal.find('"') == std::string::npos) {
            f.in_line.push_back(std::move(literal));
        }
    } else if (subject.op == Op::RawLine) {
        f.in_line.push_back(std::move(literal));
    } else if (subject.op == Op::Field && !number_like(literal)) {
        f.in_values.push_back(std::move(literal));
    }
}

} // namespace

LineFilter make_line_filter(const Plan& plan) {
    LineFilter f;
    if (!plan.where || plan.format == SourceFormat::Binary) {
        return f; // binary records have no text to search
    }
    std::vector<const Node*> parts;
    conjuncts(*plan.where, parts);
    for (const Node* n : parts) {
        switch (n->op) {
        case Op::Eq: {
            const Node* subject = n->a.get();
            const Node* lit = n->b.get();
            if (subject->op == Op::Literal) {
                std::swap(subject, lit);
            }
            if (lit->op == Op::Literal && lit->literal.type == Type::String) {
                double ignored;
                // '500' also equals the number 500, whose text in the line may differ.
                if (!json::parse_number(lit->literal.text, ignored)) {
                    add(f, *subject, lit->literal.text, is_csv(plan.format));
                }
            }
            break;
        }
        case Op::Match:
        case Op::Like:
        case Op::Contains:
            if (n->pattern) {
                add(f, *n->a, n->pattern->required_substring(), is_csv(plan.format));
            }
            break;
        default:
            break;
        }
    }
    return f;
}

bool LineFilter::may_match(std::string_view line) const noexcept {
    for (const auto& lit : in_line) {
        if (simd::find_substring(line.data(), line.size(), lit.data(), lit.size()) == nullptr) {
            return false;
        }
    }
    if (in_values.empty()) {
        return true;
    }
    bool has_escape = false;
    bool checked_escape = false;
    for (const auto& lit : in_values) {
        if (simd::find_substring(line.data(), line.size(), lit.data(), lit.size()) != nullptr) {
            continue;
        }
        if (!checked_escape) {
            has_escape = std::memchr(line.data(), '\\', line.size()) != nullptr;
            checked_escape = true;
        }
        if (!has_escape) {
            return false;
        }
    }
    return true;
}

const std::string& LineFilter::trigger() const noexcept {
    // Any raw-line literal needs no escape fallback, so prefer those; otherwise the
    // longest value literal, which is usually the rarest.
    const std::vector<std::string>& pool = in_line.empty() ? in_values : in_line;
    const std::string* best = &pool.front();
    for (const auto& lit : pool) {
        if (lit.size() > best->size()) {
            best = &lit;
        }
    }
    return *best;
}

std::string describe(const LineFilter& f) {
    std::string out;
    for (const auto& lit : f.in_line) {
        out += (out.empty() ? "" : ", ") + std::string("'") + lit + "'";
    }
    for (const auto& lit : f.in_values) {
        out += (out.empty() ? "" : ", ") + std::string("'") + lit + "' (unescaped lines)";
    }
    return out;
}

} // namespace vex::exec
