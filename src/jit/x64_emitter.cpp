#include "vex/jit/x64_emitter.hpp"

#include <stdexcept>

namespace vex::jit {

CallingConvention native_calling_convention() noexcept {
#if defined(_WIN32)
    return CallingConvention::Win64;
#else
    return CallingConvention::SysV;
#endif
}

Emitter::Label Emitter::new_label() {
    label_pos_.push_back(-1);
    return Label{static_cast<int>(label_pos_.size()) - 1};
}

void Emitter::bind(Label label) {
    if (label_pos_[static_cast<std::size_t>(label.id)] >= 0) {
        throw std::logic_error("label bound twice");
    }
    label_pos_[static_cast<std::size_t>(label.id)] = static_cast<std::int64_t>(code_.size());
}

void Emitter::imm32(std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        byte(static_cast<std::uint8_t>(v >> (8 * i)));
    }
}

void Emitter::rel32_to(Label target) {
    fixups_.push_back({code_.size(), target.id});
    imm32(0);
}

void Emitter::load_arguments(CallingConvention cc) {
    if (cc == CallingConvention::SysV) {
        byte(0x49); byte(0x89); byte(0xF8); // mov r8, rdi
        byte(0x49); byte(0x89); byte(0xF1); // mov r9, rsi
    } else {
        byte(0x49); byte(0x89); byte(0xC8); // mov r8, rcx
        byte(0x49); byte(0x89); byte(0xD1); // mov r9, rdx
    }
}

void Emitter::cmp_r8_r9() {
    byte(0x4D); byte(0x39); byte(0xC8); // cmp r8, r9
}

void Emitter::movzx_eax_byte_r8() {
    byte(0x41); byte(0x0F); byte(0xB6); byte(0x00); // movzx eax, byte [r8]
}

void Emitter::inc_r8() {
    byte(0x49); byte(0xFF); byte(0xC0); // inc r8
}

void Emitter::cmp_eax_imm32(std::uint32_t value) {
    byte(0x3D); // cmp eax, imm32 (imm8 forms would sign-extend bytes >= 0x80)
    imm32(value);
}

void Emitter::mov_eax_imm32(std::uint32_t value) {
    byte(0xB8);
    imm32(value);
}

void Emitter::jcc(Cond cond, Label target) {
    byte(0x0F);
    byte(static_cast<std::uint8_t>(0x80 | static_cast<std::uint8_t>(cond)));
    rel32_to(target);
}

void Emitter::jmp(Label target) {
    byte(0xE9);
    rel32_to(target);
}

void Emitter::ret() { byte(0xC3); }

std::vector<std::uint8_t> Emitter::finish() {
    for (const Fixup& f : fixups_) {
        const std::int64_t target = label_pos_[static_cast<std::size_t>(f.label)];
        if (target < 0) {
            throw std::logic_error("jump to an unbound label");
        }
        // rel32 is relative to the end of the 4-byte field.
        const std::int64_t rel = target - static_cast<std::int64_t>(f.at + 4);
        if (rel < INT32_MIN || rel > INT32_MAX) {
            throw std::logic_error("jump out of rel32 range");
        }
        const auto v = static_cast<std::uint32_t>(static_cast<std::int32_t>(rel));
        for (int i = 0; i < 4; ++i) {
            code_[f.at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(v >> (8 * i));
        }
    }
    return std::move(code_);
}

} // namespace vex::jit
