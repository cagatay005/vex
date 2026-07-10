#include "vex/regex/internal.hpp"
#include "vex/regex/regex.hpp"

#include <algorithm>
#include <map>

namespace vex::regex::detail {

namespace {

// A dangling arrow: state index and which of its two outputs.
struct Hole {
    int state;
    bool second;
};

struct Frag {
    int start;
    std::vector<Hole> holes;
};

ByteSet continuation_bytes() {
    ByteSet s;
    s.add_range(0x80, 0xBF);
    return s;
}

ByteSet stray_bytes() {
    ByteSet s;
    s.add_range(0x80, 0xBF);
    s.add_range(0xF8, 0xFF);
    return s;
}

class Builder {
public:
    Builder(Nfa& nfa, std::size_t max_states) : nfa_(nfa), max_states_(max_states) {}

    int add(NfaState s) {
        if (nfa_.states.size() >= max_states_) {
            throw RegexError("pattern too large (NFA state limit reached)", 0);
        }
        nfa_.states.push_back(s);
        return static_cast<int>(nfa_.states.size()) - 1;
    }

    void patch(const std::vector<Hole>& holes, int target) {
        for (const Hole& h : holes) {
            NfaState& s = nfa_.states[static_cast<std::size_t>(h.state)];
            (h.second ? s.out2 : s.out) = target;
        }
    }

    Frag byte_state(const ByteSet& set) {
        NfaState s;
        s.kind = NfaState::Kind::Byte;
        s.set = set;
        const int id = add(s);
        return {id, {{id, false}}};
    }

    Frag epsilon() {
        NfaState s;
        s.kind = NfaState::Kind::Split;
        const int id = add(s);
        return {id, {{id, false}}};
    }

    Frag concat(Frag a, Frag b) {
        patch(a.holes, b.start);
        return {a.start, std::move(b.holes)};
    }

    Frag alternate(std::vector<Frag> parts) {
        if (parts.empty()) {
            return epsilon();
        }
        Frag result = std::move(parts.back());
        parts.pop_back();
        while (!parts.empty()) {
            Frag left = std::move(parts.back());
            parts.pop_back();
            NfaState s;
            s.kind = NfaState::Kind::Split;
            s.out = left.start;
            s.out2 = result.start;
            const int id = add(s);
            std::vector<Hole> holes = std::move(left.holes);
            holes.insert(holes.end(), result.holes.begin(), result.holes.end());
            result = {id, std::move(holes)};
        }
        return result;
    }

    Frag sequence_bytes(const std::string& seq) {
        Frag f = byte_state(single(seq[0]));
        for (std::size_t i = 1; i < seq.size(); ++i) {
            f = concat(std::move(f), byte_state(single(seq[i])));
        }
        return f;
    }

    static ByteSet single(char c) {
        ByteSet s;
        s.add(static_cast<unsigned char>(c));
        return s;
    }

    // Any sequence of `len` continuation bytes.
    Frag continuation_chain(std::size_t len) {
        Frag f = byte_state(continuation_bytes());
        for (std::size_t i = 1; i < len; ++i) {
            f = concat(std::move(f), byte_state(continuation_bytes()));
        }
        return f;
    }

    // Every unit of total length `len` whose first byte is in `firsts`, except the
    // ones whose remaining bytes are listed in `excluded` (keyed by first byte).
    Frag units_except(const ByteSet& firsts, std::size_t len,
                      const std::vector<std::string>& excluded) {
        std::map<unsigned char, std::vector<std::string>> by_first;
        for (const auto& e : excluded) {
            by_first[static_cast<unsigned char>(e[0])].push_back(e.substr(1));
        }
        std::vector<Frag> parts;
        ByteSet free_firsts = firsts;
        if (len == 1) {
            for (const auto& [b, rest] : by_first) {
                free_firsts.bits[b >> 6] &= ~(std::uint64_t{1} << (b & 63));
            }
            if (!free_firsts.empty()) {
                parts.push_back(byte_state(free_firsts));
            }
            return parts.empty() ? Frag{-1, {}} : alternate(std::move(parts));
        }
        for (const auto& [b, rest] : by_first) {
            if (!firsts.has(b)) {
                continue;
            }
            free_firsts.bits[b >> 6] &= ~(std::uint64_t{1} << (b & 63));
            Frag tail = units_except(continuation_bytes(), len - 1, rest);
            if (tail.start >= 0) {
                parts.push_back(concat(byte_state(single(static_cast<char>(b))), std::move(tail)));
            }
        }
        if (!free_firsts.empty()) {
            parts.push_back(concat(byte_state(free_firsts), continuation_chain(len - 1)));
        }
        return parts.empty() ? Frag{-1, {}} : alternate(std::move(parts));
    }

    static std::size_t unit_length(unsigned char lead) {
        if (lead >= 0xC0 && lead <= 0xDF) {
            return 2;
        }
        if (lead >= 0xE0 && lead <= 0xEF) {
            return 3;
        }
        if (lead >= 0xF0 && lead <= 0xF7) {
            return 4;
        }
        return 1;
    }

    Frag char_class(const CharClass& cls) {
        using M = CharClass::Multi;
        std::vector<Frag> parts;
        ByteSet singles = cls.ascii;

        if (cls.multi == M::Only) {
            std::vector<std::string> seqs = cls.sequences;
            std::sort(seqs.begin(), seqs.end());
            seqs.erase(std::unique(seqs.begin(), seqs.end()), seqs.end());
            for (const auto& s : seqs) {
                if (s.size() == 1) {
                    singles.add(static_cast<unsigned char>(s[0]));
                } else {
                    parts.push_back(sequence_bytes(s));
                }
            }
        } else if (cls.multi == M::All || cls.multi == M::AllExcept) {
            const std::vector<std::string> none;
            std::vector<std::string> ex[5];
            if (cls.multi == M::AllExcept) {
                for (const auto& s : cls.sequences) {
                    const std::size_t n = unit_length(static_cast<unsigned char>(s[0]));
                    if (n == s.size() && (n > 1 || static_cast<unsigned char>(s[0]) >= 0x80)) {
                        ex[n].push_back(s);
                    }
                }
            }
            ByteSet lead2;
            lead2.add_range(0xC0, 0xDF);
            ByteSet lead3;
            lead3.add_range(0xE0, 0xEF);
            ByteSet lead4;
            lead4.add_range(0xF0, 0xF7);

            Frag stray = units_except(stray_bytes(), 1, ex[1]);
            if (stray.start >= 0) {
                // Fold the stray single bytes into the ASCII byte state.
                for (int i = 0; i < 4; ++i) {
                    singles.bits[static_cast<std::size_t>(i)] |=
                        nfa_.states[static_cast<std::size_t>(stray.start)].set.bits[static_cast<std::size_t>(i)];
                }
            }
            for (const auto& [lead, n] :
                 {std::pair<ByteSet, std::size_t>{lead2, 2}, {lead3, 3}, {lead4, 4}}) {
                Frag f = units_except(lead, n, ex[n]);
                if (f.start >= 0) {
                    parts.push_back(std::move(f));
                }
            }
        }
        if (!singles.empty()) {
            parts.insert(parts.begin(), byte_state(singles));
        }
        if (parts.empty()) {
            // An empty class never matches: a byte state with no bytes.
            return byte_state(ByteSet{});
        }
        return alternate(std::move(parts));
    }

    Frag build(const Ast& ast) {
        switch (ast.kind) {
        case Ast::Kind::Empty:
            return epsilon();
        case Ast::Kind::Class:
            return char_class(ast.cls);
        case Ast::Kind::Concat: {
            Frag f = build(ast.children[0]);
            for (std::size_t i = 1; i < ast.children.size(); ++i) {
                f = concat(std::move(f), build(ast.children[i]));
            }
            return f;
        }
        case Ast::Kind::Alternate: {
            std::vector<Frag> parts;
            for (const auto& c : ast.children) {
                parts.push_back(build(c));
            }
            return alternate(std::move(parts));
        }
        case Ast::Kind::Repeat:
            return repeat(ast);
        }
        return epsilon();
    }

    Frag star(const Ast& child) {
        NfaState split;
        split.kind = NfaState::Kind::Split;
        const int id = add(split);
        Frag body = build(child);
        nfa_.states[static_cast<std::size_t>(id)].out = body.start;
        patch(body.holes, id);
        return {id, {{id, true}}};
    }

    Frag optional(const Ast& child) {
        Frag body = build(child);
        NfaState split;
        split.kind = NfaState::Kind::Split;
        split.out = body.start;
        const int id = add(split);
        std::vector<Hole> holes = std::move(body.holes);
        holes.push_back({id, true});
        return {id, std::move(holes)};
    }

    Frag repeat(const Ast& r) {
        const Ast& child = r.children[0];
        std::vector<Frag> mandatory;
        for (int i = 0; i < r.min; ++i) {
            mandatory.push_back(build(child));
        }
        Frag tail{-1, {}};
        if (r.max < 0) {
            tail = star(child);
        } else if (r.max > r.min) {
            // x{0,k} as nested optionals: (x(x(x)?)?)?
            std::vector<Frag> opts;
            for (int i = r.min; i < r.max; ++i) {
                opts.push_back(optional(child));
            }
            for (std::size_t i = opts.size() - 1; i > 0; --i) {
                // Link opts[i-1]'s body end to opts[i]; keep opts[i-1]'s skip arrow.
                Frag& outer = opts[i - 1];
                std::vector<Hole> body_holes;
                std::vector<Hole> skip_holes;
                for (const Hole& h : outer.holes) {
                    (h.state == outer.start && h.second ? skip_holes : body_holes).push_back(h);
                }
                patch(body_holes, opts[i].start);
                skip_holes.insert(skip_holes.end(), opts[i].holes.begin(), opts[i].holes.end());
                outer.holes = std::move(skip_holes);
            }
            tail = std::move(opts[0]);
        }
        Frag result{-1, {}};
        for (auto& f : mandatory) {
            result = result.start < 0 ? std::move(f) : concat(std::move(result), std::move(f));
        }
        if (tail.start >= 0) {
            result = result.start < 0 ? std::move(tail) : concat(std::move(result), std::move(tail));
        }
        return result.start < 0 ? epsilon() : result;
    }

    Frag top(const TopAlternative& alt) {
        Frag f = build(alt.ast);
        NfaState m;
        m.kind = alt.anchored_end ? NfaState::Kind::MatchEnd : NfaState::Kind::MatchAny;
        const int id = add(m);
        patch(f.holes, id);
        return {f.start, {}};
    }

private:
    Nfa& nfa_;
    std::size_t max_states_;
};

} // namespace

Nfa build_nfa(const ParsedRegex& parsed, std::size_t max_states) {
    Nfa nfa;
    Builder b(nfa, max_states);
    std::vector<Frag> anchored;
    std::vector<Frag> floating;
    for (const auto& alt : parsed.alternatives) {
        (alt.anchored_start ? anchored : floating).push_back(b.top(alt));
    }

    int start = -1;
    if (!floating.empty()) {
        // loop: Split(alternatives, any-byte -> loop). The loop lets a match start anywhere.
        const Frag alts = b.alternate(std::move(floating));
        NfaState loop;
        loop.kind = NfaState::Kind::Split;
        loop.out = alts.start;
        const int loop_id = b.add(loop);
        ByteSet all;
        for (auto& w : all.bits) {
            w = ~std::uint64_t{0};
        }
        NfaState any;
        any.kind = NfaState::Kind::Byte;
        any.set = all;
        any.out = loop_id;
        const int any_id = b.add(any);
        nfa.states[static_cast<std::size_t>(loop_id)].out2 = any_id;
        start = loop_id;
    }
    if (!anchored.empty()) {
        const Frag alts = b.alternate(std::move(anchored));
        if (start < 0) {
            start = alts.start;
        } else {
            NfaState split;
            split.kind = NfaState::Kind::Split;
            split.out = alts.start;
            split.out2 = start;
            start = b.add(split);
        }
    }
    nfa.start = start;
    return nfa;
}

namespace {

// Sparse set of NFA states with O(1) clear, holding only Byte and Match states.
class StateSet {
public:
    explicit StateSet(std::size_t n) : mark_(n, 0) {}

    void clear() {
        ++generation_;
        list_.clear();
    }
    const std::vector<int>& list() const { return list_; }

    // Adds `s` and everything reachable by epsilon arrows.
    void add_closure(const Nfa& nfa, int s, std::vector<int>& stack) {
        stack.clear();
        stack.push_back(s);
        while (!stack.empty()) {
            const int cur = stack.back();
            stack.pop_back();
            if (cur < 0 || mark_[static_cast<std::size_t>(cur)] == generation_) {
                continue;
            }
            mark_[static_cast<std::size_t>(cur)] = generation_;
            const NfaState& st = nfa.states[static_cast<std::size_t>(cur)];
            if (st.kind == NfaState::Kind::Split) {
                if (st.out2 >= 0) {
                    stack.push_back(st.out2);
                }
                stack.push_back(st.out);
            } else {
                list_.push_back(cur);
            }
        }
    }

private:
    std::vector<std::uint32_t> mark_;
    std::uint32_t generation_ = 1;
    std::vector<int> list_;
};

} // namespace

bool nfa_search(const Nfa& nfa, const unsigned char* p, std::size_t n) {
    StateSet cur(nfa.states.size());
    StateSet next(nfa.states.size());
    std::vector<int> stack;
    cur.add_closure(nfa, nfa.start, stack);

    auto check = [&](const StateSet& set, bool at_end) {
        for (const int s : set.list()) {
            const auto kind = nfa.states[static_cast<std::size_t>(s)].kind;
            if (kind == NfaState::Kind::MatchAny || (at_end && kind == NfaState::Kind::MatchEnd)) {
                return true;
            }
        }
        return false;
    };

    if (check(cur, n == 0)) {
        return true;
    }
    for (std::size_t i = 0; i < n; ++i) {
        next.clear();
        for (const int s : cur.list()) {
            const NfaState& st = nfa.states[static_cast<std::size_t>(s)];
            if (st.kind == NfaState::Kind::Byte && st.set.has(p[i])) {
                next.add_closure(nfa, st.out, stack);
            }
        }
        std::swap(cur, next);
        if (cur.list().empty()) {
            return false;
        }
        if (check(cur, i + 1 == n)) {
            return true;
        }
    }
    return false;
}

} // namespace vex::regex::detail
