#include "vex/io/mapped_file.hpp"

#include <cerrno>
#include <system_error>
#include <utility>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace vex::io {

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

void MappedFile::release() noexcept {
    if (data_ != nullptr) {
        ::munmap(const_cast<char*>(data_), size_);
        data_ = nullptr;
        size_ = 0;
    }
}

} // namespace vex::io
