#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace vex::jit {

// Machine code in its own pages, never writable and executable at the same time
// (W^X): pages are mapped read-write, filled, then switched to read-execute.
class ExecutableCode {
public:
    // Returns null if the OS refuses executable memory (e.g. a hardened policy);
    // callers then fall back to an interpreter.
    static std::unique_ptr<ExecutableCode> create(const std::vector<std::uint8_t>& code);

    ~ExecutableCode();
    ExecutableCode(const ExecutableCode&) = delete;
    ExecutableCode& operator=(const ExecutableCode&) = delete;

    const void* entry() const noexcept { return memory_; }
    std::size_t size() const noexcept { return code_size_; }

private:
    ExecutableCode(void* memory, std::size_t mapped, std::size_t code_size) noexcept
        : memory_(memory), mapped_(mapped), code_size_(code_size) {}

    void* memory_;
    std::size_t mapped_;
    std::size_t code_size_;
};

} // namespace vex::jit
