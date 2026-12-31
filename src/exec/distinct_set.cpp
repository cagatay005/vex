#include "vex/exec/distinct_set.hpp"

#include "vex/exec/group_table.hpp"

#include <cstring>
#include <utility>

namespace vex::exec {

namespace {

constexpr std::size_t kFirstSlots = 16;

std::size_t slot_of(std::uint64_t bits, std::size_t mask) noexcept {
    // The low bits of most doubles are zero; mix the high ones in (splitmix64).
    bits ^= bits >> 30;
    bits *= 0xBF58476D1CE4E5B9ULL;
    bits ^= bits >> 27;
    bits *= 0x94D049BB133111EBULL;
    bits ^= bits >> 31;
    return static_cast<std::size_t>(bits) & mask;
}

// Keeps at least 3 of 8 slots empty.
bool is_full(std::size_t used, std::size_t slots) noexcept { return used * 8 >= slots * 5; }

} // namespace

void DistinctSet::add(const Value& v) {
    if (v.type == Type::Number && v.wide == 0) {
        if (v.number == 0.0) { // -0 and 0 are equal
            has_zero_ = true;
            return;
        }
        std::uint64_t bits;
        std::memcpy(&bits, &v.number, sizeof bits);
        add_number(bits);
        return;
    }
    key_.clear();
    append_key(v, key_);
    add_text(key_, hash_bytes(key_.data(), key_.size()));
}

void DistinctSet::add_number(std::uint64_t bits) {
    if (is_full(numbers_, number_slots_.size())) {
        std::vector<std::uint64_t> old = std::move(number_slots_);
        number_slots_.assign(old.empty() ? kFirstSlots : old.size() * 2, 0);
        const std::size_t mask = number_slots_.size() - 1;
        for (const std::uint64_t b : old) {
            if (b != 0) {
                std::size_t at = slot_of(b, mask);
                while (number_slots_[at] != 0) {
                    at = (at + 1) & mask;
                }
                number_slots_[at] = b;
            }
        }
    }
    const std::size_t mask = number_slots_.size() - 1;
    std::size_t at = slot_of(bits, mask);
    while (number_slots_[at] != 0) {
        if (number_slots_[at] == bits) {
            return;
        }
        at = (at + 1) & mask;
    }
    number_slots_[at] = bits;
    ++numbers_;
}

void DistinctSet::add_text(std::string_view key, std::uint64_t hash) {
    if (is_full(texts_, text_slots_.size())) {
        std::vector<Text> old = std::move(text_slots_);
        text_slots_.assign(old.empty() ? kFirstSlots : old.size() * 2, Text{});
        const std::size_t mask = text_slots_.size() - 1;
        for (const Text& t : old) {
            if (t.end != 0) {
                std::size_t at = static_cast<std::size_t>(t.hash) & mask;
                while (text_slots_[at].end != 0) {
                    at = (at + 1) & mask;
                }
                text_slots_[at] = t;
            }
        }
    }
    const std::size_t mask = text_slots_.size() - 1;
    std::size_t at = static_cast<std::size_t>(hash) & mask;
    while (text_slots_[at].end != 0) {
        const Text& t = text_slots_[at];
        if (t.hash == hash && t.size == key.size() &&
            std::memcmp(bytes_.data() + t.end - t.size, key.data(), key.size()) == 0) {
            return;
        }
        at = (at + 1) & mask;
    }
    bytes_ += key; // never empty: it starts with the type
    text_slots_[at] = Text{hash, bytes_.size(), static_cast<std::uint32_t>(key.size())};
    ++texts_;
}

void DistinctSet::merge(DistinctSet&& other) {
    if (other.size() > size()) {
        std::swap(*this, other);
    }
    has_zero_ = has_zero_ || other.has_zero_;
    for (const std::uint64_t bits : other.number_slots_) {
        if (bits != 0) {
            add_number(bits);
        }
    }
    for (const Text& t : other.text_slots_) {
        if (t.end != 0) {
            add_text(std::string_view(other.bytes_).substr(t.end - t.size, t.size), t.hash);
        }
    }
}

} // namespace vex::exec
