#include "vex/jit/exec_memory.hpp"

#include "vex/util/platform.hpp"

#include <cstring>

#if VEX_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace vex::jit {

#if VEX_WINDOWS

std::unique_ptr<ExecutableCode> ExecutableCode::create(const std::vector<std::uint8_t>& code) {
    if (code.empty()) {
        return nullptr;
    }
    SYSTEM_INFO info;
    ::GetSystemInfo(&info);
    const std::size_t page = info.dwPageSize;
    const std::size_t mapped = (code.size() + page - 1) / page * page;
    void* mem = ::VirtualAlloc(nullptr, mapped, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (mem == nullptr) {
        return nullptr;
    }
    std::memcpy(mem, code.data(), code.size());
    DWORD old = 0;
    if (!::VirtualProtect(mem, mapped, PAGE_EXECUTE_READ, &old)) {
        ::VirtualFree(mem, 0, MEM_RELEASE);
        return nullptr;
    }
    ::FlushInstructionCache(::GetCurrentProcess(), mem, mapped);
    return std::unique_ptr<ExecutableCode>(new ExecutableCode(mem, mapped, code.size()));
}

ExecutableCode::~ExecutableCode() { ::VirtualFree(memory_, 0, MEM_RELEASE); }

#else

std::unique_ptr<ExecutableCode> ExecutableCode::create(const std::vector<std::uint8_t>& code) {
    if (code.empty()) {
        return nullptr;
    }
    const auto page = static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
    const std::size_t mapped = (code.size() + page - 1) / page * page;
    void* mem = ::mmap(nullptr, mapped, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) {
        return nullptr;
    }
    std::memcpy(mem, code.data(), code.size());
    if (::mprotect(mem, mapped, PROT_READ | PROT_EXEC) != 0) {
        ::munmap(mem, mapped);
        return nullptr;
    }
    return std::unique_ptr<ExecutableCode>(new ExecutableCode(mem, mapped, code.size()));
}

ExecutableCode::~ExecutableCode() { ::munmap(memory_, mapped_); }

#endif

} // namespace vex::jit
