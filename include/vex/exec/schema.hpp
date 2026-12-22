#pragma once

#include "vex/exec/value.hpp"

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace vex::exec {

class SchemaError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Fixed-size little-endian records. Schema text, one entry per line:
//
//   # comment
//   record 24          optional; total record size (default: sum of the fields)
//   ts      u64        fields in order: u8 i8 u16 i16 u32 i32 u64 i64 f32 f64
//   sensor  u16
//   temp    f32
//   skip    2          padding bytes
//
// Every field reads as a number. 64-bit integers above 2^53 lose precision.
struct BinaryField {
    enum class Kind : std::uint8_t { U8, I8, U16, I16, U32, I32, U64, I64, F32, F64 };

    std::string name;
    Kind kind = Kind::U8;
    std::size_t offset = 0;
};

struct BinarySchema {
    std::size_t record_size = 0;
    std::vector<BinaryField> fields;
};

std::size_t field_width(BinaryField::Kind kind) noexcept;

BinarySchema parse_schema(std::string_view text); // throws SchemaError
BinarySchema load_schema(const std::string& path); // throws SchemaError

int schema_index(const BinarySchema& schema, std::string_view name) noexcept;

// Reads field `f` from a record (no alignment requirement).
double read_field(const char* record, const BinaryField& f) noexcept;
// Exact value of a u64 or i64 field.
Num read_integer_field(const char* record, const BinaryField& f) noexcept;

} // namespace vex::exec
