#include "minidb/storage/page.hpp"

#include <algorithm>

namespace minidb::storage {

Page Page::new_leaf() {
    Page p;
    p.set_page_type(PageType::Leaf);
    p.set_num_cells(0);
    p.set_cell_content_start(static_cast<uint16_t>(PAGE_SIZE));
    p.set_right_child(INVALID_PAGE);
    p.set_parent(INVALID_PAGE);
    return p;
}

Page Page::new_internal() {
    Page p;
    p.set_page_type(PageType::Internal);
    p.set_num_cells(0);
    p.set_cell_content_start(static_cast<uint16_t>(PAGE_SIZE));
    p.set_right_child(INVALID_PAGE);
    p.set_parent(INVALID_PAGE);
    return p;
}

uint16_t Page::read_u16_le(size_t offset) const {
    return static_cast<uint16_t>(data[offset]) |
           (static_cast<uint16_t>(data[offset + 1]) << 8);
}

void Page::write_u16_le(size_t offset, uint16_t value) {
    data[offset] = static_cast<uint8_t>(value & 0xFF);
    data[offset + 1] = static_cast<uint8_t>((value >> 8) & 0xFF);
}

uint32_t Page::read_u32_le(size_t offset) const {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        v |= static_cast<uint32_t>(data[offset + i]) << (8 * i);
    }
    return v;
}

void Page::write_u32_le(size_t offset, uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        data[offset + i] = static_cast<uint8_t>((value >> (8 * i)) & 0xFF);
    }
}

PageType Page::page_type() const {
    return page_type_from_byte(data[HEADER_PAGE_TYPE]).value_or(PageType::Leaf);
}

void Page::set_page_type(PageType pt) {
    data[HEADER_PAGE_TYPE] = static_cast<uint8_t>(pt);
}

uint16_t Page::num_cells() const {
    return read_u16_le(HEADER_NUM_CELLS);
}

void Page::set_num_cells(uint16_t n) {
    write_u16_le(HEADER_NUM_CELLS, n);
}

uint16_t Page::cell_content_start() const {
    return read_u16_le(HEADER_CELL_CONTENT_START);
}

void Page::set_cell_content_start(uint16_t offset) {
    write_u16_le(HEADER_CELL_CONTENT_START, offset);
}

uint32_t Page::right_child() const {
    return read_u32_le(HEADER_RIGHT_CHILD);
}

void Page::set_right_child(uint32_t page_num) {
    write_u32_le(HEADER_RIGHT_CHILD, page_num);
}

uint32_t Page::parent() const {
    return read_u32_le(HEADER_PARENT);
}

void Page::set_parent(uint32_t page_num) {
    write_u32_le(HEADER_PARENT, page_num);
}

size_t Page::cell_pointer_offset(uint16_t index) {
    return HEADER_SIZE + static_cast<size_t>(index) * CELL_POINTER_SIZE;
}

uint16_t Page::cell_offset(uint16_t index) const {
    return read_u16_le(cell_pointer_offset(index));
}

void Page::set_cell_pointer(uint16_t index, uint16_t offset) {
    write_u16_le(cell_pointer_offset(index), offset);
}

std::pair<std::span<const uint8_t>, std::span<const uint8_t>> Page::read_leaf_cell(uint16_t cell_off) const {
    const size_t off = cell_off;
    const size_t key_len = read_u32_le(off);
    const std::span<const uint8_t> key(data.data() + off + 4, key_len);
    const size_t val_len_off = off + 4 + key_len;
    const size_t val_len = read_u32_le(val_len_off);
    const std::span<const uint8_t> val(data.data() + val_len_off + 4, val_len);
    return {key, val};
}

std::pair<uint32_t, std::span<const uint8_t>> Page::read_internal_cell(uint16_t cell_off) const {
    const size_t off = cell_off;
    const uint32_t child = read_u32_le(off);
    const size_t key_len = read_u32_le(off + 4);
    const std::span<const uint8_t> key(data.data() + off + 8, key_len);
    return {child, key};
}

size_t Page::leaf_cell_size(size_t key_len, size_t val_len) {
    return 4 + key_len + 4 + val_len;
}

size_t Page::internal_cell_size(size_t key_len) {
    return 4 + 4 + key_len;
}

size_t Page::free_space() const {
    const size_t pointers_end = cell_pointer_offset(num_cells()) + CELL_POINTER_SIZE;
    const size_t content_start = cell_content_start();
    return content_start > pointers_end ? content_start - pointers_end : 0;
}

bool Page::insert_leaf_cell(uint16_t index, std::span<const uint8_t> key, std::span<const uint8_t> value) {
    const size_t cell_size = leaf_cell_size(key.size(), value.size());
    const size_t needed = cell_size + CELL_POINTER_SIZE;
    if (free_space() < needed) return false;

    const uint16_t n = num_cells();
    const size_t new_content_start = static_cast<size_t>(cell_content_start()) - cell_size;

    const size_t off = new_content_start;
    write_u32_le(off, static_cast<uint32_t>(key.size()));
    std::copy(key.begin(), key.end(), data.begin() + static_cast<std::ptrdiff_t>(off + 4));
    const size_t voff = off + 4 + key.size();
    write_u32_le(voff, static_cast<uint32_t>(value.size()));
    std::copy(value.begin(), value.end(), data.begin() + static_cast<std::ptrdiff_t>(voff + 4));

    for (uint16_t i = n; i > index; --i) {
        set_cell_pointer(i, cell_offset(i - 1));
    }
    set_cell_pointer(index, static_cast<uint16_t>(new_content_start));
    set_num_cells(n + 1);
    set_cell_content_start(static_cast<uint16_t>(new_content_start));
    return true;
}

bool Page::insert_internal_cell(uint16_t index, uint32_t left_child, std::span<const uint8_t> key) {
    const size_t cell_size = internal_cell_size(key.size());
    const size_t needed = cell_size + CELL_POINTER_SIZE;
    if (free_space() < needed) return false;

    const uint16_t n = num_cells();
    const size_t new_content_start = static_cast<size_t>(cell_content_start()) - cell_size;

    const size_t off = new_content_start;
    write_u32_le(off, left_child);
    write_u32_le(off + 4, static_cast<uint32_t>(key.size()));
    std::copy(key.begin(), key.end(), data.begin() + static_cast<std::ptrdiff_t>(off + 8));

    for (uint16_t i = n; i > index; --i) {
        set_cell_pointer(i, cell_offset(i - 1));
    }
    set_cell_pointer(index, static_cast<uint16_t>(new_content_start));
    set_num_cells(n + 1);
    set_cell_content_start(static_cast<uint16_t>(new_content_start));
    return true;
}

void Page::delete_cell(uint16_t index) {
    const uint16_t n = num_cells();
    if (index >= n) return;
    for (uint16_t i = index; i + 1 < n; ++i) {
        set_cell_pointer(i, cell_offset(i + 1));
    }
    set_num_cells(n - 1);
}

}  // namespace minidb::storage
