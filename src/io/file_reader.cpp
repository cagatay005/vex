#include "vex/io/file_reader.hpp"

#include "vex/util/platform.hpp"

#include <algorithm>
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
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace vex::io {

namespace {

constexpr std::size_t kMaxRead = std::size_t{1} << 30; // fits every system's length type

[[noreturn]] void not_regular(const std::string& path) {
    throw std::system_error(std::make_error_code(std::errc::invalid_argument),
                            "'" + path + "' is not a regular file");
}

#if VEX_WINDOWS

[[noreturn]] void fail(DWORD error, const std::string& what) {
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
        throw std::system_error(std::make_error_code(std::errc::no_such_file_or_directory), what);
    }
    throw std::system_error(static_cast<int>(error), std::system_category(), what);
}

std::wstring widen(const std::string& utf8) {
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

HANDLE to_handle(std::intptr_t h) noexcept { return reinterpret_cast<HANDLE>(h); }

#else

[[noreturn]] void fail(int error, const std::string& what) {
    throw std::system_error(error, std::generic_category(), what);
}

#endif

} // namespace

#if VEX_WINDOWS

FileReader FileReader::open(const std::string& path) {
    FileReader reader; // closes the handle if anything below throws
    reader.path_ = path;
    const HANDLE h = ::CreateFileW(widen(path).c_str(), GENERIC_READ,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
                                   nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        fail(::GetLastError(), "cannot open '" + path + "'");
    }
    reader.handle_ = reinterpret_cast<std::intptr_t>(h);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!::GetFileInformationByHandle(h, &info)) {
        fail(::GetLastError(), "cannot stat '" + path + "'");
    }
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        not_regular(path);
    }
    reader.size_ = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    return reader;
}

std::size_t FileReader::read_at(std::uint64_t offset, char* buffer, std::size_t count) const {
    OVERLAPPED where{}; // gives the position; the handle itself is synchronous
    where.Offset = static_cast<DWORD>(offset);
    where.OffsetHigh = static_cast<DWORD>(offset >> 32);
    DWORD got = 0;
    if (!::ReadFile(to_handle(handle_), buffer, static_cast<DWORD>(std::min(count, kMaxRead)), &got,
                    &where)) {
        const DWORD error = ::GetLastError();
        if (error == ERROR_HANDLE_EOF) {
            return 0;
        }
        fail(error, "cannot read '" + path_ + "'");
    }
    return got;
}

void FileReader::close() noexcept {
    if (handle_ != -1) {
        ::CloseHandle(to_handle(handle_));
        handle_ = -1;
    }
}

#else

FileReader FileReader::open(const std::string& path) {
    FileReader reader; // closes the descriptor if anything below throws
    reader.path_ = path;
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        fail(errno, "cannot open '" + path + "'");
    }
    reader.handle_ = fd;
    struct stat st {};
    if (::fstat(fd, &st) != 0) {
        fail(errno, "cannot stat '" + path + "'");
    }
    if (!S_ISREG(st.st_mode)) {
        not_regular(path);
    }
    reader.size_ = static_cast<std::uint64_t>(st.st_size);
    return reader;
}

std::size_t FileReader::read_at(std::uint64_t offset, char* buffer, std::size_t count) const {
    while (true) {
        const ssize_t got = ::pread(static_cast<int>(handle_), buffer, std::min(count, kMaxRead),
                                    static_cast<off_t>(offset));
        if (got >= 0) {
            return static_cast<std::size_t>(got);
        }
        if (errno != EINTR) {
            fail(errno, "cannot read '" + path_ + "'");
        }
    }
}

void FileReader::close() noexcept {
    if (handle_ != -1) {
        ::close(static_cast<int>(handle_));
        handle_ = -1;
    }
}

#endif

FileReader::~FileReader() { close(); }

FileReader::FileReader(FileReader&& other) noexcept
    : handle_(std::exchange(other.handle_, -1)), size_(std::exchange(other.size_, 0)),
      path_(std::move(other.path_)) {}

FileReader& FileReader::operator=(FileReader&& other) noexcept {
    if (this != &other) {
        close();
        handle_ = std::exchange(other.handle_, -1);
        size_ = std::exchange(other.size_, 0);
        path_ = std::move(other.path_);
    }
    return *this;
}

} // namespace vex::io
