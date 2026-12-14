#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace minidb {

/// Supported SQL column data types.
enum class DataType : uint8_t {
    Integer = 1,
    Real = 2,
    Text = 3,
    Boolean = 4,
};

std::string data_type_to_string(DataType dt);
DataType data_type_from_str(const std::string& name);
uint8_t data_type_tag(DataType dt);
DataType data_type_from_tag(uint8_t tag);

/// Dynamically-typed runtime value matching MiniDB binary encoding.
class Value {
public:
    using Variant = std::variant<std::monostate, int64_t, double, std::string, bool>;

    Value() : data_(std::monostate{}) {}
    static Value null() { return Value(); }
    static Value integer(int64_t v) { return Value(Variant{v}); }
    static Value real(double v) { return Value(Variant{v}); }
    static Value text(std::string v) { return Value(Variant{std::move(v)}); }
    static Value boolean(bool v) { return Value(Variant{v}); }

    bool is_null() const noexcept { return std::holds_alternative<std::monostate>(data_); }
    bool is_integer() const noexcept { return std::holds_alternative<int64_t>(data_); }
    bool is_real() const noexcept { return std::holds_alternative<double>(data_); }
    bool is_text() const noexcept { return std::holds_alternative<std::string>(data_); }
    bool is_boolean() const noexcept { return std::holds_alternative<bool>(data_); }

    int64_t as_integer() const { return std::get<int64_t>(data_); }
    double as_real() const { return std::get<double>(data_); }
    const std::string& as_text() const { return std::get<std::string>(data_); }
    bool as_boolean() const { return std::get<bool>(data_); }

    std::optional<DataType> data_type() const noexcept;
    std::string to_string() const;

    /// Serialize into `[type_tag(1)] [payload]`.
    std::vector<uint8_t> serialize() const;

    /// Deserialize from `data` starting at `offset`, returning `(value, bytes_consumed)`.
    static std::pair<Value, size_t> deserialize(std::span<const uint8_t> data, size_t offset);

    bool operator==(const Value& other) const { return data_ == other.data_; }
    bool operator!=(const Value& other) const { return data_ != other.data_; }

private:
    explicit Value(Variant data) : data_(std::move(data)) {}
    Variant data_;
};

/// Column schema definition within a table.
struct Column {
    std::string name;
    DataType data_type;
    bool is_primary_key = false;
    bool is_nullable = true;
    bool is_autoincrement = false;

    bool operator==(const Column& other) const = default;
};

/// Ordered collection of values representing a single table row.
struct Row {
    std::vector<Value> values;

    Row() = default;
    explicit Row(std::vector<Value> vals) : values(std::move(vals)) {}

    std::vector<uint8_t> serialize() const;
    static Row deserialize(std::span<const uint8_t> data);

    bool operator==(const Row& other) const = default;
};

}  // namespace minidb
