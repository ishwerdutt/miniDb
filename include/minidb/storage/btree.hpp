#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "minidb/storage/pager.hpp"

namespace minidb::storage {

/// Disk-backed B-Tree over a Pager with lexicographically sorted byte-slice keys.
class BTree {
public:
    uint32_t root_page;

    BTree(Pager& pager, uint32_t root_page) : root_page(root_page), pager_(pager) {}

    std::optional<std::vector<uint8_t>> find(std::span<const uint8_t> key);
    void insert(std::vector<uint8_t> key, std::vector<uint8_t> value);
    bool remove(std::span<const uint8_t> key);
    std::vector<std::pair<std::vector<uint8_t>, std::vector<uint8_t>>> scan();

private:
    std::optional<std::vector<uint8_t>> find_in_page(uint32_t page_num, std::span<const uint8_t> key);
    uint32_t find_child_for_key(uint32_t page_num, std::span<const uint8_t> key);
    uint32_t find_leaf(uint32_t page_num, std::span<const uint8_t> key);

    void insert_into_leaf(uint32_t page_num, std::span<const uint8_t> key, std::span<const uint8_t> value);
    void split_leaf(uint32_t old_page_num, uint16_t insert_idx,
                    std::span<const uint8_t> new_key, std::span<const uint8_t> new_val);
    void insert_into_parent(uint32_t left_child, std::span<const uint8_t> key, uint32_t right_child);
    void split_internal(uint32_t page_num, uint16_t insert_idx,
                        uint32_t left_child, std::span<const uint8_t> key, uint32_t right_child);
    void scan_page(uint32_t page_num,
                   std::vector<std::pair<std::vector<uint8_t>, std::vector<uint8_t>>>& results);

    Pager& pager_;
};

}  // namespace minidb::storage
