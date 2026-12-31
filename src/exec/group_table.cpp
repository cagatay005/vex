#include "vex/exec/group_table.hpp"

#include <cstring>

namespace vex::exec {

namespace {

constexpr std::uint64_t kMul = 0x9E3779B97F4A7C15ULL;

inline std::uint64_t mix(std::uint64_t x) noexcept {
    // splitmix64 finalizer
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ULL;
    x ^= x >> 27;
    x *= 0x94D049BB133111EBULL;
    x ^= x >> 31;
    return x;
}

constexpr char kWideNumber = 'W'; // tag of an integer beyond 2^53, unlike every Type

} // namespace

void append_key(const Value& v, std::string& out) {
    // Distinct integers beyond 2^53 can share a double: those carry the exact value too.
    const bool wide_number = v.type == Type::Number && v.wide != 0;
    out += wide_number ? kWideNumber : static_cast<char>(v.type);
    switch (v.type) {
    case Type::Null:
        break;
    case Type::Bool:
        out += v.boolean ? '\1' : '\0';
        break;
    case Type::Number: {
        double d = v.number == 0.0 ? 0.0 : v.number; // -0 and +0 share a group
        char bytes[sizeof d];
        std::memcpy(bytes, &d, sizeof d);
        out.append(bytes, sizeof d);
        if (wide_number) {
            char wide[sizeof v.wide];
            std::memcpy(wide, &v.wide, sizeof v.wide);
            out.append(wide, sizeof v.wide);
        }
        break;
    }
    case Type::String: {
        const auto n = static_cast<std::uint32_t>(v.text.size());
        char bytes[sizeof n];
        std::memcpy(bytes, &n, sizeof n);
        out.append(bytes, sizeof n);
        out.append(v.text);
        break;
    }
    }
}

std::uint64_t hash_bytes(const char* data, std::size_t size) noexcept {
    std::uint64_t h = 0x243F6A8885A308D3ULL ^ (size * kMul);
    std::size_t i = 0;
    for (; i + 8 <= size; i += 8) {
        std::uint64_t w;
        std::memcpy(&w, data + i, 8);
        h = (h ^ mix(w)) * kMul;
    }
    if (i < size) {
        std::uint64_t w = 0;
        std::memcpy(&w, data + i, size - i);
        h = (h ^ mix(w ^ (size - i))) * kMul;
    }
    return mix(h);
}

GroupTable::GroupTable() : slots_(64), mask_(63) {}

std::uint32_t GroupTable::find_or_insert(const Value* keys, std::size_t count) {
    buffer_.clear();
    for (std::size_t i = 0; i < count; ++i) {
        append_key(keys[i], buffer_);
    }
    const std::uint64_t h = hash_bytes(buffer_.data(), buffer_.size());
    std::size_t pos = h & mask_;
    while (true) {
        const Slot& slot = slots_[pos];
        if (slot.group_plus_one == 0) {
            break;
        }
        if (slot.hash == h && serialized_[slot.group_plus_one - 1] == buffer_) {
            return slot.group_plus_one - 1;
        }
        pos = (pos + 1) & mask_;
    }

    const auto group = static_cast<std::uint32_t>(group_keys_.size());
    serialized_.push_back(buffer_);
    std::vector<Cell> cells;
    cells.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        cells.push_back(Cell::from(keys[i]));
    }
    group_keys_.push_back(std::move(cells));
    slots_[pos] = Slot{h, group + 1};

    if (group_keys_.size() * 10 > slots_.size() * 7) {
        grow();
    }
    return group;
}

void GroupTable::grow() {
    std::vector<Slot> old = std::move(slots_);
    slots_.assign(old.size() * 2, Slot{});
    mask_ = slots_.size() - 1;
    for (const Slot& s : old) {
        if (s.group_plus_one == 0) {
            continue;
        }
        std::size_t pos = s.hash & mask_;
        while (slots_[pos].group_plus_one != 0) {
            pos = (pos + 1) & mask_;
        }
        slots_[pos] = s;
    }
}

} // namespace vex::exec
