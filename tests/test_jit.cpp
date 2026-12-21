#include "test.hpp"

#include "vex/jit/exec_memory.hpp"
#include "vex/jit/x64_emitter.hpp"
#include "vex/regex/regex.hpp"
#include "vex/util/platform.hpp"

#include <random>
#include <string>
#include <vector>

using namespace vex::jit;
using vex::regex::Regex;

namespace {

std::vector<std::uint8_t> bytes(std::initializer_list<int> list) {
    std::vector<std::uint8_t> out;
    for (const int b : list) {
        out.push_back(static_cast<std::uint8_t>(b));
    }
    return out;
}

using JitFn = int (*)(const unsigned char*, const unsigned char*);

VEX_NO_SANITIZE_FUNCTION int call_jit(JitFn fn, const unsigned char* begin, const unsigned char* end) {
    return fn(begin, end);
}

} // namespace

TEST_CASE("jit: emitter encodes the expected bytes") {
    Emitter e;
    const auto top = e.new_label();
    e.bind(top);
    e.load_arguments(CallingConvention::SysV);
    e.load_arguments(CallingConvention::Win64);
    e.cmp_r8_r9();
    e.movzx_eax_byte_r8();
    e.inc_r8();
    e.cmp_eax_imm32(0xC3);
    e.mov_eax_imm32(1);
    e.jcc(Cond::Below, top);
    e.jmp(top);
    e.ret();
    const auto code = e.finish();
    const auto expected = bytes({
        0x49, 0x89, 0xF8, 0x49, 0x89, 0xF1,       // mov r8, rdi; mov r9, rsi
        0x49, 0x89, 0xC8, 0x49, 0x89, 0xD1,       // mov r8, rcx; mov r9, rdx
        0x4D, 0x39, 0xC8,                         // cmp r8, r9
        0x41, 0x0F, 0xB6, 0x00,                   // movzx eax, byte [r8]
        0x49, 0xFF, 0xC0,                         // inc r8
        0x3D, 0xC3, 0x00, 0x00, 0x00,             // cmp eax, 0xC3
        0xB8, 0x01, 0x00, 0x00, 0x00,             // mov eax, 1
        0x0F, 0x82, 0xDA, 0xFF, 0xFF, 0xFF,       // jb top (-38)
        0xE9, 0xD5, 0xFF, 0xFF, 0xFF,             // jmp top (-43)
        0xC3,                                     // ret
    });
    CHECK(code == expected);
}

TEST_CASE("jit: unbound label is an error") {
    Emitter e;
    e.jmp(e.new_label());
    CHECK_THROWS(e.finish());
}

#if VEX_X86_64
TEST_CASE("jit: emitted function runs") {
    // returns 1 if the input is non-empty and its first byte is below 'm'
    Emitter e;
    const auto no = e.new_label();
    e.load_arguments(native_calling_convention());
    e.cmp_r8_r9();
    e.jcc(Cond::AboveOrEqual, no);
    e.movzx_eax_byte_r8();
    e.cmp_eax_imm32('m');
    e.jcc(Cond::AboveOrEqual, no);
    e.mov_eax_imm32(1);
    e.ret();
    e.bind(no);
    e.mov_eax_imm32(0);
    e.ret();
    const auto code = ExecutableCode::create(e.finish());
    CHECK(code != nullptr);
    if (!code) {
        return;
    }
    const auto fn = reinterpret_cast<JitFn>(const_cast<void*>(code->entry()));
    const unsigned char a[] = "apple";
    const unsigned char z[] = "zebra";
    CHECK_EQ(call_jit(fn, a, a + 5), 1);
    CHECK_EQ(call_jit(fn, z, z + 5), 0);
    CHECK_EQ(call_jit(fn, a, a), 0);
}

TEST_CASE("jit: regex JIT agrees with the NFA on random bytes") {
    const char* patterns[] = {
        "ERR_[0-9]+",  "^GET /api/(v1|v2)/",  "(a|b)*abb$",   "[^\\x00-\\x7f]+",
        "^.{2,4}$",    "[çğış]{2}",          "\\d+\\.\\d+",   "(?i)timeout|refused",
        "x?y?z?$",     "[\\x80-\\xff]",      "^$",            "a{3,5}b",
        "ç|ğ|ü",       "[^a]{3}",            "\\s+\\S",       ".",
    };
    std::mt19937 rng(77);
    const std::string alphabet = std::string("abxyzGET/api1v20ERR_ .\t") + "\xc3\xa7\xc4\x9f\xff\x80";
    int jitted = 0;
    for (const char* pattern : patterns) {
        const Regex re = Regex::compile(pattern);
        if (!re.has_jit()) {
            continue;
        }
        ++jitted;
        for (int t = 0; t < 4000; ++t) {
            std::string text(rng() % 24, 'a');
            for (auto& c : text) {
                c = alphabet[rng() % alphabet.size()];
            }
            if (rng() % 8 == 0) {
                text = std::string("GET /api/v1/") + text;
            }
            const bool want = re.search_nfa(text);
            if (re.search_jit(text) != want || re.search_dfa(text) != want ||
                re.search(text) != want) {
                CHECK_EQ(std::string(pattern) + " on '" + text + "'",
                         std::string(want ? "match" : "no match"));
                return;
            }
        }
    }
    CHECK_EQ(jitted, 16);
}

TEST_CASE("jit: describe mentions the JIT") {
    const Regex re = Regex::compile("ERR_[0-9]+ (timeout|reset)");
    CHECK(re.has_jit());
    CHECK(re.describe().find("jit(") != std::string::npos);
}
#endif
