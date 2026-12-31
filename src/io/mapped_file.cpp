#include "vex/io/mapped_file.hpp"

#include "vex/util/platform.hpp"

#include <cerrno>
#include <system_error>
#include <utility>

#if VEX_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <atomic>
#include <csignal>
#include <cstdint>
#include <fcntl.h>
#include <mutex>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace vex::io {

#if VEX_WINDOWS

namespace {

[[noreturn]] void throw_last_error(const std::string& what) {
    throw std::system_error(static_cast<int>(::GetLastError()), std::system_category(), what);
}

std::wstring widen(const std::string& utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int n = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(),
                                        static_cast<int>(utf8.size()), nullptr, 0);
    if (n <= 0) {
        throw std::system_error(std::make_error_code(std::errc::invalid_argument),
                                "path is not valid UTF-8: '" + utf8 + "'");
    }
    std::wstring wide(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()),
                          wide.data(), n);
    return wide;
}

struct HandleGuard {
    HANDLE h;
    ~HandleGuard() {
        if (h != nullptr && h != INVALID_HANDLE_VALUE) {
            ::CloseHandle(h);
        }
    }
};

} // namespace

MappedFile MappedFile::open(const std::string& path, AccessPattern pattern) {
    const DWORD flags = pattern == AccessPattern::Sequential ? FILE_FLAG_SEQUENTIAL_SCAN
                                                             : FILE_FLAG_RANDOM_ACCESS;
    HandleGuard file{::CreateFileW(widen(path).c_str(), GENERIC_READ,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | flags, nullptr)};
    if (file.h == INVALID_HANDLE_VALUE) {
        const DWORD err = ::GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            throw std::system_error(std::make_error_code(std::errc::no_such_file_or_directory),
                                    "cannot open '" + path + "'");
        }
        throw std::system_error(static_cast<int>(err), std::system_category(),
                                "cannot open '" + path + "'");
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (!::GetFileInformationByHandle(file.h, &info)) {
        throw_last_error("cannot stat '" + path + "'");
    }
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        throw std::system_error(std::make_error_code(std::errc::invalid_argument),
                                "'" + path + "' is not a regular file");
    }
    const auto size = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    if (size == 0) {
        return MappedFile{};
    }
    HandleGuard mapping{::CreateFileMappingW(file.h, nullptr, PAGE_READONLY, 0, 0, nullptr)};
    if (mapping.h == nullptr) {
        throw_last_error("cannot map '" + path + "'");
    }
    void* view = ::MapViewOfFile(mapping.h, FILE_MAP_READ, 0, 0, 0);
    if (view == nullptr) {
        throw_last_error("cannot map '" + path + "'");
    }
    return MappedFile{static_cast<const char*>(view), static_cast<std::size_t>(size)};
}

bool MappedFile::damaged() const noexcept { return false; }

bool MappedFile::any_damaged() noexcept { return false; }

void MappedFile::release() noexcept {
    if (data_ != nullptr) {
        ::UnmapViewOfFile(data_);
        data_ = nullptr;
        size_ = 0;
    }
}

#else

namespace {

[[noreturn]] void throw_errno(const std::string& what) {
    throw std::system_error(errno, std::generic_category(), what);
}

// Closes the descriptor on every exit path; the mapping stays valid after close.
struct FdGuard {
    int fd;
    ~FdGuard() {
        if (fd >= 0) {
            ::close(fd);
        }
    }
};

// ---------------------------------------------------------------- SIGBUS guard
//
// Touching a page of a mapping whose file has since been truncated raises SIGBUS,
// which would kill the process. Every mapping is registered in a fixed table; the
// handler replaces the vanished part of a registered mapping with zero pages (a
// fresh anonymous mapping at the same address), marks it damaged and returns, so
// the faulting read is retried and sees zeros. Faults elsewhere go to the handler
// that was installed before.

// As many as Linux allows mappings per process by default (vm.max_map_count), since
// a file pattern can map thousands of files. Unused slots cost no memory: the table
// is zero-initialized and its pages are only touched on use.
constexpr int kGuardSlots = 65536;

struct GuardSlot {
    std::atomic<std::uintptr_t> begin{0}; // 0 = free
    std::atomic<std::uintptr_t> end{0};
    std::atomic<bool> damaged{false};
};

GuardSlot g_slots[kGuardSlots];
std::atomic<int> g_slots_used{0}; // slots at and above this were never taken
std::atomic<bool> g_any_damaged{false};
std::uintptr_t g_page_size = 4096;
struct sigaction g_previous {};

void on_sigbus(int sig, siginfo_t* info, void* context) {
    // Only a fault raised by the kernel (si_code > 0) carries a fault address; a
    // SIGBUS sent with kill/raise does not.
    const bool fault = info != nullptr && info->si_code > 0;
    const auto addr = fault ? reinterpret_cast<std::uintptr_t>(info->si_addr) : 0;
    const int used = fault ? g_slots_used.load(std::memory_order_acquire) : 0;
    for (int i = 0; i < used; ++i) {
        GuardSlot& slot = g_slots[i];
        const std::uintptr_t begin = slot.begin.load(std::memory_order_acquire);
        const std::uintptr_t end = slot.end.load(std::memory_order_acquire);
        if (begin == 0 || addr < begin || addr >= end) {
            continue;
        }
        // Truncation removes the tail of the file, so everything from the faulting
        // page to the end of the mapping is replaced at once.
        const std::uintptr_t page = addr & ~(g_page_size - 1);
        void* zeros = ::mmap(reinterpret_cast<void*>(page), end - page, PROT_READ,
                             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        if (zeros != MAP_FAILED) {
            slot.damaged.store(true, std::memory_order_release);
            g_any_damaged.store(true, std::memory_order_release);
            return;
        }
        break;
    }
    // Not one of ours (or the repair failed): let the previous handler decide.
    if ((g_previous.sa_flags & SA_SIGINFO) != 0) {
        if (g_previous.sa_sigaction != nullptr) {
            g_previous.sa_sigaction(sig, info, context);
            return;
        }
    } else if (g_previous.sa_handler != SIG_DFL && g_previous.sa_handler != SIG_IGN) {
        g_previous.sa_handler(sig);
        return;
    }
    // Default action: restore it. A fault repeats when the handler returns and
    // then terminates the process as it would have without this handler; a sent
    // signal does not repeat, so it is raised again.
    ::sigaction(SIGBUS, &g_previous, nullptr);
    if (!fault) {
        ::raise(sig);
    }
}

void install_sigbus_guard() {
    static std::once_flag once;
    std::call_once(once, [] {
        const long page = ::sysconf(_SC_PAGESIZE);
        if (page > 0) {
            g_page_size = static_cast<std::uintptr_t>(page);
        }
        struct sigaction action {};
        action.sa_sigaction = on_sigbus;
        action.sa_flags = SA_SIGINFO | SA_NODEFER;
        sigemptyset(&action.sa_mask);
        ::sigaction(SIGBUS, &action, &g_previous);
    });
}

// Registers a mapping; returns its slot, or -1 if the table is full (the mapping
// is then simply unguarded).
int guard_mapping(const void* data, std::size_t size) {
    install_sigbus_guard();
    const auto begin = reinterpret_cast<std::uintptr_t>(data);
    // Start after the slot taken last, so mapping many files stays linear.
    static std::atomic<unsigned> cursor{0};
    for (int tries = 0; tries < kGuardSlots; ++tries) {
        const int i = static_cast<int>(cursor.fetch_add(1) % kGuardSlots);
        std::uintptr_t expected = 0;
        if (g_slots[i].begin.compare_exchange_strong(expected, begin, std::memory_order_acq_rel)) {
            g_slots[i].damaged.store(false, std::memory_order_relaxed);
            g_slots[i].end.store(begin + size, std::memory_order_release);
            int used = g_slots_used.load(std::memory_order_relaxed);
            while (used <= i && !g_slots_used.compare_exchange_weak(used, i + 1)) {
            }
            return i;
        }
    }
    return -1;
}

void unguard_mapping(int slot) noexcept {
    if (slot >= 0) {
        g_slots[slot].end.store(0, std::memory_order_release);
        g_slots[slot].begin.store(0, std::memory_order_release);
    }
}

} // namespace

bool MappedFile::damaged() const noexcept {
    return guard_ >= 0 && g_slots[guard_].damaged.load(std::memory_order_acquire);
}

bool MappedFile::any_damaged() noexcept { return g_any_damaged.load(std::memory_order_acquire); }

MappedFile MappedFile::open(const std::string& path, AccessPattern pattern) {
    FdGuard guard{::open(path.c_str(), O_RDONLY | O_CLOEXEC)};
    if (guard.fd < 0) {
        throw_errno("cannot open '" + path + "'");
    }

    struct stat st {};
    if (::fstat(guard.fd, &st) != 0) {
        throw_errno("cannot stat '" + path + "'");
    }
    if (!S_ISREG(st.st_mode)) {
        throw std::system_error(std::make_error_code(std::errc::invalid_argument),
                                "'" + path + "' is not a regular file");
    }

    const auto size = static_cast<std::size_t>(st.st_size);
    if (size == 0) {
        return MappedFile{};
    }

    void* addr = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, guard.fd, 0);
    if (addr == MAP_FAILED) {
        throw_errno("cannot mmap '" + path + "'");
    }

    // Advisory only: a failure here must not fail the open.
    const int advice = pattern == AccessPattern::Sequential ? MADV_SEQUENTIAL : MADV_RANDOM;
    (void)::madvise(addr, size, advice);

    return MappedFile{static_cast<const char*>(addr), size, guard_mapping(addr, size)};
}

void MappedFile::release() noexcept {
    if (data_ != nullptr) {
        unguard_mapping(guard_); // before munmap: the range may be reused at once
        guard_ = -1;
        ::munmap(const_cast<char*>(data_), size_);
        data_ = nullptr;
        size_ = 0;
    }
}

#endif

MappedFile::~MappedFile() { release(); }

MappedFile::MappedFile(MappedFile&& other) noexcept
    : data_(std::exchange(other.data_, nullptr)), size_(std::exchange(other.size_, 0)),
      guard_(std::exchange(other.guard_, -1)) {}

MappedFile& MappedFile::operator=(MappedFile&& other) noexcept {
    if (this != &other) {
        release();
        data_ = std::exchange(other.data_, nullptr);
        size_ = std::exchange(other.size_, 0);
        guard_ = std::exchange(other.guard_, -1);
    }
    return *this;
}

} // namespace vex::io
