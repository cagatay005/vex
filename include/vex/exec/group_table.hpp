#pragma once

#include "vex/exec/value.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace vex::exec {

std::uint64_t hash_bytes(const char* data, std::size_t size) noexcept;

// Appends a canonical byte string for `v`: two values get the same bytes exactly when
// GROUP BY and DISTINCT treat them as equal. No encoding is a prefix of another one,
// so the encodings of a tuple can simply be concatenated.
void append_key(const Value& v, std::string& out);

// Open-addressing (linear probing) hash table from a tuple of key values to a dense
// group id. Keys are serialized into a canonical byte string, so 1 and 1.0 land in
// the same group while the number 500 and the string "500" do not.
class GroupTable {
public:
    GroupTable();

    // Returns the group id of `keys`, creating the group if it is new.
    std::uint32_t find_or_insert(const Value* keys, std::size_t count);

    std::size_t size() const noexcept { return group_keys_.size(); }
    const std::vector<Cell>& keys(std::uint32_t group) const noexcept { return group_keys_[group]; }

private:
    struct Slot {
        std::uint64_t hash = 0;
        std::uint32_t group_plus_one = 0; // 0 = empty
    };

    void grow();

    std::vector<Slot> slots_;
    std::size_t mask_ = 0;
    std::vector<std::string> serialized_; // per group
    std::vector<std::vector<Cell>> group_keys_;
    std::string buffer_;
};

} // namespace vex::exec
