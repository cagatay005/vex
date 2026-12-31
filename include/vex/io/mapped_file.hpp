#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace vex::io {

enum class AccessPattern { Sequential, Random };

// Read-only memory mapping of a whole file. Move-only; unmaps on destruction.
// An empty file is valid and yields an empty view without calling mmap.
class MappedFile {
public:
    static MappedFile open(const std::string& path,
                           AccessPattern pattern = AccessPattern::Sequential);

    MappedFile() = default;
    ~MappedFile();

    MappedFile(MappedFile&& other) noexcept;
    MappedFile& operator=(MappedFile&& other) noexcept;
    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;

    const char* data() const noexcept { return data_; }
    std::size_t size() const noexcept { return size_; }
    bool empty() const noexcept { return size_ == 0; }
    std::string_view view() const noexcept { return {data_, size_}; }

    // True if part of the file vanished while it was mapped, typically because it
    // was truncated (log rotation) or the disk failed. Reading such a page would
    // kill the process with SIGBUS; instead the missing pages read as zero bytes
    // and this flag is set, so the caller can report that the result is incomplete.
    // Only POSIX systems need this: Windows refuses to truncate a mapped file.
    bool damaged() const noexcept;

    // True if any mapping of this process was ever damaged: a cheap first check for
    // code that watches many files.
    static bool any_damaged() noexcept;

private:
    MappedFile(const char* data, std::size_t size, int guard = -1) noexcept
        : data_(data), size_(size), guard_(guard) {}
    void release() noexcept;

    const char* data_ = nullptr;
    std::size_t size_ = 0;
    int guard_ = -1; // slot in the SIGBUS guard table (POSIX), -1 if none
};

} // namespace vex::io
