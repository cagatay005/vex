#pragma once

#include "vex/exec/value.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace vex::exec {

// The different values of COUNT(DISTINCT x), with the equality of GROUP BY (see
// append_key). Ordinary numbers are kept as 8 bytes each and everything else as bytes
// in one buffer: no allocation per value.
class DistinctSet {
public:
    void add(const Value& v); // not NULL
    void merge(DistinctSet&& other);
    std::size_t size() const noexcept { return numbers_ + texts_ + (has_zero_ ? 1 : 0); }

private:
    struct Text {
        std::uint64_t hash = 0;
        std::uint64_t end = 0; // bytes_[end - size, end); 0 = empty slot
        std::uint32_t size = 0;
    };

    void add_number(std::uint64_t bits);
    void add_text(std::string_view key, std::uint64_t hash);

    // Open addressing with linear probing; the sizes are powers of two.
    std::vector<std::uint64_t> number_slots_; // bits of a double; 0 = empty
    std::size_t numbers_ = 0;
    bool has_zero_ = false;
    std::vector<Text> text_slots_;
    std::size_t texts_ = 0;
    std::string bytes_;
    std::string key_; // reused by add
};

} // namespace vex::exec
