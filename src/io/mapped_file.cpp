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
#include <fcntl.h>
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

} // namespace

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

    return MappedFile{static_cast<const char*>(addr), size};
}

void MappedFile::release() noexcept {
    if (data_ != nullptr) {
        ::munmap(const_cast<char*>(data_), size_);
        data_ = nullptr;
        size_ = 0;
    }
}

#endif

MappedFile::~MappedFile() { release(); }

MappedFile::MappedFile(MappedFile&& other) noexcept
    : data_(std::exchange(other.data_, nullptr)), size_(std::exchange(other.size_, 0)) {}

MappedFile& MappedFile::operator=(MappedFile&& other) noexcept {
    if (this != &other) {
        release();
        data_ = std::exchange(other.data_, nullptr);
        size_ = std::exchange(other.size_, 0);
    }
    return *this;
}

} // namespace vex::io
