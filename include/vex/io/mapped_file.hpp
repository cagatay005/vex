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

private:
    MappedFile(const char* data, std::size_t size) noexcept : data_(data), size_(size) {}
    void release() noexcept;

    const char* data_ = nullptr;
    std::size_t size_ = 0;
};

} // namespace vex::io
