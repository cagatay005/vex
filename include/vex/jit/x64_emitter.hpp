#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace vex::jit {

enum class CallingConvention { SysV, Win64 };

CallingConvention native_calling_convention() noexcept;

// Condition codes after an unsigned comparison.
enum class Cond : std::uint8_t {
    Below = 0x2,        // jb   (CF=1)
    AboveOrEqual = 0x3, // jae  (CF=0)
    Equal = 0x4,        // je
    NotEqual = 0x5,     // jne
    BelowOrEqual = 0x6, // jbe
    Above = 0x7,        // ja
};

// A tiny x86-64 assembler: exactly the instructions the regex JIT needs, with
// forward/backward labels and 32-bit relative jumps.
//
// Register use (all caller-saved on both SysV and Win64, so no prologue saves):
//   r8  = current input pointer, r9 = end pointer, eax = current byte / result.
class Emitter {
public:
    struct Label {
        int id = -1;
    };

    Label new_label();
    void bind(Label label);

    // Moves the two pointer arguments into r8 and r9.
    void load_arguments(CallingConvention cc);

    void cmp_r8_r9();          // cmp r8, r9
    void movzx_eax_byte_r8();  // movzx eax, byte [r8]
    void inc_r8();             // inc r8
    void cmp_eax_imm32(std::uint32_t value); // cmp eax, imm32
    void mov_eax_imm32(std::uint32_t value); // mov eax, imm32
    void jcc(Cond cond, Label target);       // jcc rel32
    void jmp(Label target);                  // jmp rel32
    void ret();

    std::size_t size() const noexcept { return code_.size(); }

    // Resolves jumps and returns the machine code. Throws std::logic_error if a
    // jump targets a label that was never bound.
    std::vector<std::uint8_t> finish();

private:
    void byte(std::uint8_t b) { code_.push_back(b); }
    void imm32(std::uint32_t v);
    void rel32_to(Label target);

    std::vector<std::uint8_t> code_;
    std::vector<std::int64_t> label_pos_;
    struct Fixup {
        std::size_t at; // position of the rel32 field
        int label;
    };
    std::vector<Fixup> fixups_;
};

} // namespace vex::jit
