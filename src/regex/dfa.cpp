#include "vex/regex/internal.hpp"

#include <algorithm>
#include <map>

namespace vex::regex::detail {

namespace {

// Bytes that every NFA byte-set treats the same way share one class, which keeps
// the transition table narrow (typically a handful of classes instead of 256).
int compute_byte_classes(const Nfa& nfa, std::array<std::uint8_t, 256>& class_of) {
    std::array<int, 256> cls{};
    int count = 1;
    for (const auto& st : nfa.states) {
        if (st.kind != NfaState::Kind::Byte) {
            continue;
        }
        std::map<std::pair<int, bool>, int> remap;
        int next = 0;
        for (int b = 0; b < 256; ++b) {
            const auto key = std::make_pair(cls[static_cast<std::size_t>(b)],
                                            st.set.has(static_cast<unsigned char>(b)));
            auto it = remap.find(key);
            if (it == remap.end()) {
                it = remap.emplace(key, next++).first;
            }
            cls[static_cast<std::size_t>(b)] = it->second;
        }
        count = next;
    }
    for (int b = 0; b < 256; ++b) {
        class_of[static_cast<std::size_t>(b)] = static_cast<std::uint8_t>(cls[static_cast<std::size_t>(b)]);
    }
    return count;
}

void closure(const Nfa& nfa, const std::vector<int>& seeds, std::vector<int>& out,
             std::vector<std::uint32_t>& mark, std::uint32_t& generation) {
    ++generation;
    out.clear();
    std::vector<int> stack(seeds.rbegin(), seeds.rend());
    while (!stack.empty()) {
        const int s = stack.back();
        stack.pop_back();
        if (s < 0 || mark[static_cast<std::size_t>(s)] == generation) {
            continue;
        }
        mark[static_cast<std::size_t>(s)] = generation;
        const NfaState& st = nfa.states[static_cast<std::size_t>(s)];
        if (st.kind == NfaState::Kind::Split) {
            if (st.out2 >= 0) {
                stack.push_back(st.out2);
            }
            stack.push_back(st.out);
        } else {
            out.push_back(s);
        }
    }
    std::sort(out.begin(), out.end());
}

} // namespace

bool build_dfa(const Nfa& nfa, std::size_t max_states, Dfa& dfa) {
    dfa = Dfa{};
    dfa.classes = compute_byte_classes(nfa, dfa.class_of);

    std::array<int, 256> representative{};
    representative.fill(-1);
    for (int b = 255; b >= 0; --b) {
        representative[dfa.class_of[static_cast<std::size_t>(b)]] = b;
    }

    std::map<std::vector<int>, int> ids;
    std::vector<std::vector<int>> sets;
    std::vector<std::uint32_t> mark(nfa.states.size(), 0);
    std::uint32_t generation = 0;

    auto intern = [&](std::vector<int>&& set) -> int {
        auto it = ids.find(set);
        if (it != ids.end()) {
            return it->second;
        }
        const int id = static_cast<int>(sets.size());
        bool now = false;
        bool end = false;
        for (const int s : set) {
            const auto kind = nfa.states[static_cast<std::size_t>(s)].kind;
            now = now || kind == NfaState::Kind::MatchAny;
            end = end || kind == NfaState::Kind::MatchEnd;
        }
        dfa.accept_now.push_back(now);
        dfa.accept_end.push_back(now || end);
        dfa.dead.push_back(set.empty());
        ids.emplace(set, id);
        sets.push_back(std::move(set));
        return id;
    };

    std::vector<int> start;
    closure(nfa, {nfa.start}, start, mark, generation);
    dfa.start = intern(std::move(start));

    std::vector<int> seeds;
    std::vector<int> target;
    for (std::size_t s = 0; s < sets.size(); ++s) {
        if (sets.size() > max_states) {
            return false;
        }
        dfa.next.resize((s + 1) * static_cast<std::size_t>(dfa.classes));
        for (int c = 0; c < dfa.classes; ++c) {
            int to;
            if (dfa.accept_now[s] || dfa.dead[s]) {
                to = static_cast<int>(s); // absorbing
            } else {
                const auto b = static_cast<unsigned char>(representative[static_cast<std::size_t>(c)]);
                seeds.clear();
                for (const int ns : sets[s]) {
                    const NfaState& st = nfa.states[static_cast<std::size_t>(ns)];
                    if (st.kind == NfaState::Kind::Byte && st.set.has(b)) {
                        seeds.push_back(st.out);
                    }
                }
                closure(nfa, seeds, target, mark, generation);
                to = intern(std::move(target));
                target = {};
            }
            dfa.next[s * static_cast<std::size_t>(dfa.classes) + static_cast<std::size_t>(c)] = to;
        }
    }
    return sets.size() <= max_states;
}

} // namespace vex::regex::detail
