#include "vex/regex/internal.hpp"

#include <optional>

namespace vex::regex::detail {

namespace {

// The exact text a class matches, if it matches exactly one unit.
std::optional<std::string> single_unit(const CharClass& cls) {
    int ascii_count = 0;
    int ascii_byte = -1;
    for (int b = 0; b < 128; ++b) {
        if (cls.ascii.has(static_cast<unsigned char>(b))) {
            ++ascii_count;
            ascii_byte = b;
        }
    }
    if (cls.multi == CharClass::Multi::None && ascii_count == 1) {
        return std::string(1, static_cast<char>(ascii_byte));
    }
    if (cls.multi == CharClass::Multi::Only && ascii_count == 0 && !cls.sequences.empty()) {
        for (const auto& s : cls.sequences) {
            if (s != cls.sequences[0]) {
                return std::nullopt;
            }
        }
        return cls.sequences[0];
    }
    return std::nullopt;
}

// The exact text an AST matches, if it matches exactly one string.
std::optional<std::string> exact(const Ast& a) {
    switch (a.kind) {
    case Ast::Kind::Empty:
        return std::string();
    case Ast::Kind::Class:
        return single_unit(a.cls);
    case Ast::Kind::Concat: {
        std::string out;
        for (const auto& c : a.children) {
            auto part = exact(c);
            if (!part) {
                return std::nullopt;
            }
            out += *part;
        }
        return out;
    }
    case Ast::Kind::Repeat:
        if (a.max == a.min) {
            auto part = exact(a.children[0]);
            if (!part) {
                return std::nullopt;
            }
            std::string out;
            for (int i = 0; i < a.min; ++i) {
                out += *part;
            }
            return out;
        }
        return std::nullopt;
    case Ast::Kind::Alternate:
        return std::nullopt;
    }
    return std::nullopt;
}

void flatten(const Ast& a, std::vector<const Ast*>& out) {
    if (a.kind == Ast::Kind::Concat) {
        for (const auto& c : a.children) {
            flatten(c, out);
        }
    } else {
        out.push_back(&a);
    }
}

} // namespace

std::string required_literal(const ParsedRegex& parsed) {
    if (parsed.alternatives.size() != 1 || parsed.case_insensitive) {
        return {};
    }
    std::vector<const Ast*> items;
    flatten(parsed.alternatives[0].ast, items);

    std::string best;
    std::string run;
    auto close_run = [&] {
        if (run.size() > best.size()) {
            best = run;
        }
        run.clear();
    };
    for (const Ast* item : items) {
        if (auto text = exact(*item)) {
            run += *text;
            continue;
        }
        if (item->kind == Ast::Kind::Repeat && item->min >= 1) {
            if (auto text = exact(item->children[0])) {
                // x{2,5}: "xx" is certain, then the run ends.
                for (int i = 0; i < item->min; ++i) {
                    run += *text;
                }
            }
        }
        close_run();
    }
    close_run();
    return best;
}

} // namespace vex::regex::detail
