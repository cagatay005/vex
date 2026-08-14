#include "vex/jit/exec_memory.hpp"

#include <cstring>

#include <sys/mman.h>
#include <unistd.h>

namespace vex::jit {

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

} // namespace vex::jit
