#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

namespace minidb::storage {

constexpr size_t PAGE_SIZE = 4096;

constexpr size_t HEADER_PAGE_TYPE = 0;           // 1 byte
constexpr size_t HEADER_NUM_CELLS = 1;           // 2 bytes (u16 LE)
constexpr size_t HEADER_CELL_CONTENT_START = 3;  // 2 bytes (u16 LE)
constexpr size_t HEADER_RIGHT_CHILD = 5;         // 4 bytes (u32 LE)
constexpr size_t HEADER_PARENT = 9;              // 4 bytes (u32 LE)
constexpr size_t HEADER_SIZE = 13;

constexpr size_t CELL_POINTER_SIZE = 2;
constexpr uint32_t INVALID_PAGE = 0xFFFFFFFFu;

enum class PageType : uint8_t {
    Leaf = 0x0D,
    Internal = 0x05,
};

inline std::optional<PageType> page_type_from_byte(uint8_t b) {
    if (b == 0x0D) return PageType::Leaf;
    if (b == 0x05) return PageType::Internal;
    return std::nullopt;
}

/// Fixed-size 4 KiB slotted page buffer.
class Page {
public:
    std::array<uint8_t, PAGE_SIZE> data{};

    static Page new_leaf();
    static Page new_internal();

    PageType page_type() const;
    void set_page_type(PageType pt);

    uint16_t num_cells() const;
    void set_num_cells(uint16_t n);

    uint16_t cell_content_start() const;
    void set_cell_content_start(uint16_t offset);

    uint32_t right_child() const;
    void set_right_child(uint32_t page_num);

    uint32_t parent() const;
    void set_parent(uint32_t page_num);

    uint16_t cell_offset(uint16_t index) const;
    void write_u32_le(size_t offset, uint32_t value);

    std::pair<std::span<const uint8_t>, std::span<const uint8_t>> read_leaf_cell(uint16_t cell_off) const;
    std::pair<uint32_t, std::span<const uint8_t>> read_internal_cell(uint16_t cell_off) const;

    static size_t leaf_cell_size(size_t key_len, size_t val_len);
    static size_t internal_cell_size(size_t key_len);

    size_t free_space() const;

    bool insert_leaf_cell(uint16_t index, std::span<const uint8_t> key, std::span<const uint8_t> value);
    bool insert_internal_cell(uint16_t index, uint32_t left_child, std::span<const uint8_t> key);
    void delete_cell(uint16_t index);

private:
    static size_t cell_pointer_offset(uint16_t index);
    void set_cell_pointer(uint16_t index, uint16_t offset);
    uint16_t read_u16_le(size_t offset) const;
    void write_u16_le(size_t offset, uint16_t value);
    uint32_t read_u32_le(size_t offset) const;
};

}  // namespace minidb::storage
