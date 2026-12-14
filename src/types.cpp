#include "minidb/types.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <sstream>

#include "minidb/error.hpp"

namespace minidb {

namespace {

constexpr uint8_t TAG_NULL = 0;
constexpr uint8_t TAG_INTEGER = 1;
constexpr uint8_t TAG_REAL = 2;
constexpr uint8_t TAG_TEXT = 3;
constexpr uint8_t TAG_BOOLEAN = 4;

std::string to_upper_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

void append_u16_le(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}

void append_u32_le(std::vector<uint8_t>& buf, uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        buf.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
    }
}

void append_u64_le(std::vector<uint8_t>& buf, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        buf.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
    }
}

uint16_t read_u16_le(std::span<const uint8_t> data, size_t off) {
    return static_cast<uint16_t>(data[off]) |
           (static_cast<uint16_t>(data[off + 1]) << 8);
}

uint32_t read_u32_le(std::span<const uint8_t> data, size_t off) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        v |= static_cast<uint32_t>(data[off + i]) << (8 * i);
    }
    return v;
}

uint64_t read_u64_le(std::span<const uint8_t> data, size_t off) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<uint64_t>(data[off + i]) << (8 * i);
    }
    return v;
}

}  // namespace

std::string data_type_to_string(DataType dt) {
    switch (dt) {
        case DataType::Integer: return "INTEGER";
        case DataType::Real: return "REAL";
        case DataType::Text: return "TEXT";
        case DataType::Boolean: return "BOOLEAN";
    }
    return "UNKNOWN";
}

DataType data_type_from_str(const std::string& name) {
    const std::string upper = to_upper_ascii(name);
    if (upper == "INTEGER" || upper == "INT") return DataType::Integer;
    if (upper == "REAL" || upper == "FLOAT" || upper == "DOUBLE") return DataType::Real;
    if (upper == "TEXT" || upper == "VARCHAR" || upper == "STRING") return DataType::Text;
    if (upper == "BOOLEAN" || upper == "BOOL") return DataType::Boolean;
    throw DbError::parse("Unknown data type: '" + name + "'");
}

uint8_t data_type_tag(DataType dt) {
    return static_cast<uint8_t>(dt);
}

DataType data_type_from_tag(uint8_t tag) {
    switch (tag) {
        case 1: return DataType::Integer;
        case 2: return DataType::Real;
        case 3: return DataType::Text;
        case 4: return DataType::Boolean;
        default: throw DbError::storage("Unknown type tag: " + std::to_string(tag));
    }
}

std::optional<DataType> Value::data_type() const noexcept {
    if (is_null()) return std::nullopt;
    if (is_integer()) return DataType::Integer;
    if (is_real()) return DataType::Real;
    if (is_text()) return DataType::Text;
    return DataType::Boolean;
}

std::string Value::to_string() const {
    if (is_null()) return "NULL";
    if (is_integer()) return std::to_string(as_integer());
    if (is_real()) {
        std::ostringstream oss;
        oss << as_real();
        return oss.str();
    }
    if (is_text()) return as_text();
    return as_boolean() ? "true" : "false";
}

std::vector<uint8_t> Value::serialize() const {
    std::vector<uint8_t> buf;
    if (is_null()) {
        buf.push_back(TAG_NULL);
    } else if (is_integer()) {
        buf.push_back(TAG_INTEGER);
        uint64_t raw = 0;
        const int64_t v = as_integer();
        std::memcpy(&raw, &v, sizeof(raw));
        append_u64_le(buf, raw);
    } else if (is_real()) {
        buf.push_back(TAG_REAL);
        uint64_t raw = 0;
        const double v = as_real();
        std::memcpy(&raw, &v, sizeof(raw));
        append_u64_le(buf, raw);
    } else if (is_text()) {
        buf.push_back(TAG_TEXT);
        const std::string& s = as_text();
        append_u32_le(buf, static_cast<uint32_t>(s.size()));
        buf.insert(buf.end(), s.begin(), s.end());
    } else {
        buf.push_back(TAG_BOOLEAN);
        buf.push_back(as_boolean() ? 1 : 0);
    }
    return buf;
}

std::pair<Value, size_t> Value::deserialize(std::span<const uint8_t> data, size_t offset) {
    if (offset >= data.size()) {
        throw DbError::storage("Unexpected end of data");
    }
    const uint8_t tag = data[offset];
    switch (tag) {
        case TAG_NULL:
            return {Value::null(), 1};
        case TAG_INTEGER: {
            const size_t start = offset + 1;
            if (start + 8 > data.size()) {
                throw DbError::storage("Truncated integer value");
            }
            const uint64_t raw = read_u64_le(data, start);
            int64_t v = 0;
            std::memcpy(&v, &raw, sizeof(v));
            return {Value::integer(v), 9};
        }
        case TAG_REAL: {
            const size_t start = offset + 1;
            if (start + 8 > data.size()) {
                throw DbError::storage("Truncated real value");
            }
            const uint64_t raw = read_u64_le(data, start);
            double v = 0.0;
            std::memcpy(&v, &raw, sizeof(v));
            return {Value::real(v), 9};
        }
        case TAG_TEXT: {
            const size_t len_start = offset + 1;
            if (len_start + 4 > data.size()) {
                throw DbError::storage("Truncated text length");
            }
            const size_t len = read_u32_le(data, len_start);
            const size_t str_start = len_start + 4;
            if (str_start + len > data.size()) {
                throw DbError::storage("Truncated text value");
            }
            std::string s(reinterpret_cast<const char*>(data.data() + str_start), len);
            return {Value::text(std::move(s)), 1 + 4 + len};
        }
        case TAG_BOOLEAN: {
            if (offset + 1 >= data.size()) {
                throw DbError::storage("Truncated boolean value");
            }
            return {Value::boolean(data[offset + 1] != 0), 2};
        }
        default:
            throw DbError::storage("Unknown type tag: " + std::to_string(tag));
    }
}

std::vector<uint8_t> Row::serialize() const {
    std::vector<uint8_t> buf;
    append_u16_le(buf, static_cast<uint16_t>(values.size()));
    for (const auto& v : values) {
        auto encoded = v.serialize();
        buf.insert(buf.end(), encoded.begin(), encoded.end());
    }
    return buf;
}

Row Row::deserialize(std::span<const uint8_t> data) {
    if (data.size() < 2) {
        throw DbError::storage("Row data too short");
    }
    const size_t num_cols = read_u16_le(data, 0);
    size_t offset = 2;
    std::vector<Value> values;
    values.reserve(num_cols);
    for (size_t i = 0; i < num_cols; ++i) {
        auto [val, consumed] = Value::deserialize(data, offset);
        offset += consumed;
        values.push_back(std::move(val));
    }
    return Row(std::move(values));
}

}  // namespace minidb
