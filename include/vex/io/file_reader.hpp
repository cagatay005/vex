#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace vex::io {

// Positioned reads from a regular file. Every thread should open its own reader: on
// Windows, reads through one handle wait for each other.
//
// Reading into a small reused buffer is the default on Windows, where a mapping costs
// more than the copy: each 4 KiB page of a new mapping faults on first use, and
// unmapping a large file takes long on one thread after the query is done. On Linux
// mapping is faster.
class FileReader {
public:
    static FileReader open(const std::string& path);

    FileReader() = default;
    ~FileReader();
    FileReader(FileReader&& other) noexcept;
    FileReader& operator=(FileReader&& other) noexcept;
    FileReader(const FileReader&) = delete;
    FileReader& operator=(const FileReader&) = delete;

    std::uint64_t size() const noexcept { return size_; } // when it was opened

    // Reads up to `count` bytes at `offset`; 0 only at the end of the file.
    std::size_t read_at(std::uint64_t offset, char* buffer, std::size_t count) const;

private:
    void close() noexcept;

    std::intptr_t handle_ = -1; // descriptor or HANDLE
    std::uint64_t size_ = 0;
    std::string path_;
};

} // namespace vex::io
