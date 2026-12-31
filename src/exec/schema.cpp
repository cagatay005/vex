#include "vex/exec/schema.hpp"

#include "vex/scan/encoding.hpp"

#include <charconv>
#include <cstring>
#include <fstream>
#include <sstream>

namespace vex::exec {

namespace {

struct KindName {
    const char* name;
    BinaryField::Kind kind;
};

constexpr KindName kKinds[] = {
    {"u8", BinaryField::Kind::U8},   {"i8", BinaryField::Kind::I8},
    {"u16", BinaryField::Kind::U16}, {"i16", BinaryField::Kind::I16},
    {"u32", BinaryField::Kind::U32}, {"i32", BinaryField::Kind::I32},
    {"u64", BinaryField::Kind::U64}, {"i64", BinaryField::Kind::I64},
    {"f32", BinaryField::Kind::F32}, {"f64", BinaryField::Kind::F64},
};

[[noreturn]] void fail(std::size_t line, const std::string& message) {
    throw SchemaError("schema line " + std::to_string(line) + ": " + message);
}

bool parse_size(std::string_view text, std::size_t& out) {
    const auto res = std::from_chars(text.data(), text.data() + text.size(), out);
    return res.ec == std::errc{} && res.ptr == text.data() + text.size();
}

bool valid_name(std::string_view name) {
    if (name.empty() || (name[0] >= '0' && name[0] <= '9')) {
        return false;
    }
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_';
        if (!ok) {
            return false;
        }
    }
    return true;
}

template <typename T>
T load(const char* p) noexcept {
    T v;
    std::memcpy(&v, p, sizeof v); // x86-64 is little-endian, as is the format
    return v;
}

} // namespace

std::size_t field_width(BinaryField::Kind kind) noexcept {
    switch (kind) {
    case BinaryField::Kind::U8:
    case BinaryField::Kind::I8:
        return 1;
    case BinaryField::Kind::U16:
    case BinaryField::Kind::I16:
        return 2;
    case BinaryField::Kind::U32:
    case BinaryField::Kind::I32:
    case BinaryField::Kind::F32:
        return 4;
    case BinaryField::Kind::U64:
    case BinaryField::Kind::I64:
    case BinaryField::Kind::F64:
        return 8;
    }
    return 0;
}

BinarySchema parse_schema(std::string_view text) {
    if (scan::has_utf16_bom(text)) {
        throw SchemaError("schema is UTF-16 text; save it as UTF-8");
    }
    BinarySchema schema;
    std::size_t offset = 0;
    std::size_t declared_size = 0;
    std::size_t line_no = 0;
    std::istringstream in{std::string(scan::skip_utf8_bom(text))};
    std::string line;
    while (std::getline(in, line)) {
        ++line_no;
        if (const auto hash = line.find('#'); hash != std::string::npos) {
            line.resize(hash);
        }
        std::istringstream words(line);
        std::string a;
        std::string b;
        std::string extra;
        if (!(words >> a)) {
            continue;
        }
        if (!(words >> b)) {
            fail(line_no, "expected '<name> <type>', 'skip <bytes>' or 'record <bytes>'");
        }
        if (words >> extra) {
            fail(line_no, "unexpected '" + extra + "'");
        }
        if (a == "record") {
            if (!parse_size(b, declared_size) || declared_size == 0) {
                fail(line_no, "invalid record size '" + b + "'");
            }
            continue;
        }
        if (a == "skip") {
            std::size_t n = 0;
            if (!parse_size(b, n) || n == 0) {
                fail(line_no, "invalid skip size '" + b + "'");
            }
            offset += n;
            continue;
        }
        if (!valid_name(a)) {
            fail(line_no, "invalid field name '" + a + "'");
        }
        if (schema_index(schema, a) >= 0) {
            fail(line_no, "duplicate field '" + a + "'");
        }
        BinaryField f;
        f.name = a;
        bool known = false;
        for (const auto& k : kKinds) {
            if (b == k.name) {
                f.kind = k.kind;
                known = true;
            }
        }
        if (!known) {
            fail(line_no, "unknown type '" + b + "' (u8 i8 u16 i16 u32 i32 u64 i64 f32 f64)");
        }
        f.offset = offset;
        offset += field_width(f.kind);
        schema.fields.push_back(std::move(f));
    }
    if (schema.fields.empty()) {
        throw SchemaError("schema has no fields");
    }
    if (declared_size != 0 && declared_size < offset) {
        throw SchemaError("record size " + std::to_string(declared_size) +
                          " is smaller than the fields (" + std::to_string(offset) + " bytes)");
    }
    schema.record_size = declared_size != 0 ? declared_size : offset;
    return schema;
}

BinarySchema load_schema(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw SchemaError("cannot read schema '" + path + "'");
    }
    std::ostringstream text;
    text << in.rdbuf();
    try {
        return parse_schema(text.str());
    } catch (const SchemaError& e) {
        throw SchemaError(path + ": " + e.what());
    }
}

int schema_index(const BinarySchema& schema, std::string_view name) noexcept {
    for (std::size_t i = 0; i < schema.fields.size(); ++i) {
        if (schema.fields[i].name == name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

Num read_integer_field(const char* record, const BinaryField& f) noexcept {
    const char* p = record + f.offset;
    if (f.kind == BinaryField::Kind::U64) {
        return Num::of_integer(false, load<std::uint64_t>(p));
    }
    const auto v = load<std::int64_t>(p);
    // The magnitude of INT64_MIN does not fit in int64, but it does in uint64.
    const std::uint64_t magnitude =
        v < 0 ? std::uint64_t{0} - static_cast<std::uint64_t>(v) : static_cast<std::uint64_t>(v);
    return Num::of_integer(v < 0, magnitude);
}

double read_field(const char* record, const BinaryField& f) noexcept {
    const char* p = record + f.offset;
    switch (f.kind) {
    case BinaryField::Kind::U8:
        return load<std::uint8_t>(p);
    case BinaryField::Kind::I8:
        return load<std::int8_t>(p);
    case BinaryField::Kind::U16:
        return load<std::uint16_t>(p);
    case BinaryField::Kind::I16:
        return load<std::int16_t>(p);
    case BinaryField::Kind::U32:
        return load<std::uint32_t>(p);
    case BinaryField::Kind::I32:
        return load<std::int32_t>(p);
    case BinaryField::Kind::U64:
        return static_cast<double>(load<std::uint64_t>(p));
    case BinaryField::Kind::I64:
        return static_cast<double>(load<std::int64_t>(p));
    case BinaryField::Kind::F32:
        return load<float>(p);
    case BinaryField::Kind::F64:
        return load<double>(p);
    }
    return 0.0;
}

} // namespace vex::exec
