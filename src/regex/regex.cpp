#include "vex/regex/regex.hpp"

#include "vex/jit/exec_memory.hpp"
#include "vex/regex/internal.hpp"
#include "vex/simd/memmem.hpp"
#include "vex/util/platform.hpp"

#include <cstdlib>

namespace vex::regex {

struct Regex::Impl {
    std::string pattern;
    detail::Nfa nfa;
    detail::Dfa dfa;
    bool dfa_ok = false;
    std::string literal;       // required substring, empty if none
    bool literal_only = false; // the pattern is exactly an unanchored literal

    using JitFn = int (*)(const unsigned char*, const unsigned char*);
    std::unique_ptr<jit::ExecutableCode> jit_code;
    JitFn jit = nullptr;
};

namespace {

constexpr std::size_t kMaxJitCode = 4 << 20;

bool jit_allowed(const CompileOptions& options) {
#if VEX_X86_64
    const char* env = std::getenv("VEX_JIT");
    return options.use_jit && !(env != nullptr && env[0] == '0');
#else
    (void)options;
    return false;
#endif
}

bool is_plain_literal(const detail::ParsedRegex& parsed, const std::string& literal) {
    if (parsed.alternatives.size() != 1 || parsed.case_insensitive || literal.empty()) {
        return false;
    }
    const auto& alt = parsed.alternatives[0];
    if (alt.anchored_start || alt.anchored_end) {
        return false;
    }
    // Rebuild the exact text the pattern matches and compare with the literal.
    std::vector<const detail::Ast*> stack{&alt.ast};
    std::string text;
    while (!stack.empty()) {
        const detail::Ast* a = stack.back();
        stack.pop_back();
        if (a->kind == detail::Ast::Kind::Concat) {
            for (auto it = a->children.rbegin(); it != a->children.rend(); ++it) {
                stack.push_back(&*it);
            }
        } else if (a->kind == detail::Ast::Kind::Class) {
            const auto& cls = a->cls;
            int count = 0;
            int byte = -1;
            for (int b = 0; b < 128; ++b) {
                if (cls.ascii.has(static_cast<unsigned char>(b))) {
                    ++count;
                    byte = b;
                }
            }
            if (cls.multi == detail::CharClass::Multi::None && count == 1) {
                text += static_cast<char>(byte);
            } else if (cls.multi == detail::CharClass::Multi::Only && count == 0 &&
                       cls.sequences.size() == 1) {
                text += cls.sequences[0];
            } else {
                return false;
            }
        } else if (a->kind != detail::Ast::Kind::Empty) {
            return false;
        }
    }
    return text == literal;
}

} // namespace

Regex Regex::compile(std::string_view pattern, const CompileOptions& options) {
    auto impl = std::make_shared<Impl>();
    impl->pattern = std::string(pattern);
    const detail::ParsedRegex parsed = detail::parse(pattern);
    impl->nfa = detail::build_nfa(parsed, options.max_nfa_states);
    if (options.use_prefilter) {
        impl->literal = detail::required_literal(parsed);
        impl->literal_only = is_plain_literal(parsed, impl->literal);
    }
    if (options.use_dfa) {
        impl->dfa_ok = detail::build_dfa(impl->nfa, options.max_dfa_states, impl->dfa);
    }
    if (impl->dfa_ok && jit_allowed(options)) {
        const auto code =
            detail::compile_dfa_x64(impl->dfa, jit::native_calling_convention(), kMaxJitCode);
        impl->jit_code = jit::ExecutableCode::create(code);
        if (impl->jit_code) {
            impl->jit = reinterpret_cast<Impl::JitFn>(const_cast<void*>(impl->jit_code->entry()));
        }
    }
    Regex r;
    r.impl_ = std::move(impl);
    return r;
}

bool Regex::search_nfa(std::string_view text) const {
    return detail::nfa_search(impl_->nfa, reinterpret_cast<const unsigned char*>(text.data()),
                              text.size());
}

bool Regex::search_dfa(std::string_view text) const {
    return detail::dfa_search(impl_->dfa, reinterpret_cast<const unsigned char*>(text.data()),
                              text.size());
}

VEX_NO_SANITIZE_FUNCTION bool Regex::search_jit(std::string_view text) const {
    const auto* p = reinterpret_cast<const unsigned char*>(text.data());
    return impl_->jit(p, p + text.size()) != 0;
}

bool Regex::search(std::string_view text) const {
    const Impl& m = *impl_;
    if (!m.literal.empty()) {
        const bool found = simd::find_substring(text.data(), text.size(), m.literal.data(),
                                                m.literal.size()) != nullptr;
        if (!found || m.literal_only) {
            return found;
        }
    }
    if (m.jit != nullptr) {
        return search_jit(text);
    }
    if (m.dfa_ok) {
        return search_dfa(text);
    }
    return search_nfa(text);
}

bool Regex::has_dfa() const noexcept { return impl_->dfa_ok; }
bool Regex::has_jit() const noexcept { return impl_->jit != nullptr; }
std::size_t Regex::dfa_states() const noexcept { return impl_->dfa_ok ? impl_->dfa.size() : 0; }
const std::string& Regex::prefilter() const noexcept { return impl_->literal; }

std::string Regex::describe() const {
    const Impl& m = *impl_;
    std::string out = "regex /" + m.pattern + "/";
    if (m.literal_only) {
        out += " literal";
    } else if (m.dfa_ok) {
        out += m.jit != nullptr ? " jit(" + std::to_string(m.jit_code->size()) + " bytes x86-64), "
                                : " ";
        out += "dfa(" + std::to_string(m.dfa.size()) + " states, " +
               std::to_string(m.dfa.classes) + " classes)";
    } else {
        out += " nfa(" + std::to_string(m.nfa.states.size()) + " states)";
    }
    if (!m.literal.empty() && !m.literal_only) {
        out += " prefilter '" + m.literal + "'";
    }
    return out;
}

} // namespace vex::regex
