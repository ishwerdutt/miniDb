#include "minidb/storage/btree.hpp"

#include <algorithm>
#include <cstring>

#include "minidb/error.hpp"

namespace minidb::storage {

namespace {

int compare_bytes(std::span<const uint8_t> a, std::span<const uint8_t> b) {
    const size_t min_len = std::min(a.size(), b.size());
    if (min_len > 0) {
        const int cmp = std::memcmp(a.data(), b.data(), min_len);
        if (cmp != 0) return cmp;
    }
    if (a.size() < b.size()) return -1;
    if (a.size() > b.size()) return 1;
    return 0;
}

}  // namespace

std::optional<std::vector<uint8_t>> BTree::find(std::span<const uint8_t> key) {
    return find_in_page(root_page, key);
}

std::optional<std::vector<uint8_t>> BTree::find_in_page(uint32_t page_num, std::span<const uint8_t> key) {
    const Page& page = pager_.get_page(page_num);
    if (page.page_type() == PageType::Leaf) {
        const uint16_t n = page.num_cells();
        for (uint16_t i = 0; i < n; ++i) {
            auto [k, v] = page.read_leaf_cell(page.cell_offset(i));
            const int cmp = compare_bytes(k, key);
            if (cmp == 0) {
                return std::vector<uint8_t>(v.begin(), v.end());
            }
            if (cmp > 0) {
                return std::nullopt;
            }
        }
        return std::nullopt;
    }

    const uint32_t child = find_child_for_key(page_num, key);
    return find_in_page(child, key);
}

uint32_t BTree::find_child_for_key(uint32_t page_num, std::span<const uint8_t> key) {
    const Page& page = pager_.get_page(page_num);
    const uint16_t n = page.num_cells();
    for (uint16_t i = 0; i < n; ++i) {
        auto [child, k] = page.read_internal_cell(page.cell_offset(i));
        if (compare_bytes(key, k) < 0) {
            return child;
        }
    }
    const uint32_t right = page.right_child();
    if (right == INVALID_PAGE) {
        throw DbError::storage("Internal node has no right child");
    }
    return right;
}

uint32_t BTree::find_leaf(uint32_t page_num, std::span<const uint8_t> key) {
    const Page& page = pager_.get_page(page_num);
    if (page.page_type() == PageType::Leaf) {
        return page_num;
    }
    const uint32_t child = find_child_for_key(page_num, key);
    return find_leaf(child, key);
}

void BTree::insert(std::vector<uint8_t> key, std::vector<uint8_t> value) {
    const uint32_t leaf = find_leaf(root_page, key);
    insert_into_leaf(leaf, key, value);
}

void BTree::insert_into_leaf(uint32_t page_num, std::span<const uint8_t> key, std::span<const uint8_t> value) {
    uint16_t insert_idx = 0;
    {
        const Page& page = pager_.get_page(page_num);
        const uint16_t n = page.num_cells();
        insert_idx = n;
        for (uint16_t i = 0; i < n; ++i) {
            auto [k, _] = page.read_leaf_cell(page.cell_offset(i));
            const int cmp = compare_bytes(k, key);
            if (cmp == 0) {
                throw DbError::primary_key_violation("");
            }
            if (cmp > 0) {
                insert_idx = i;
                break;
            }
        }
    }

    {
        Page& page = pager_.get_page_mut(page_num);
        if (page.insert_leaf_cell(insert_idx, key, value)) {
            return;
        }
    }

    split_leaf(page_num, insert_idx, key, value);
}

void BTree::split_leaf(uint32_t old_page_num, uint16_t insert_idx,
                       std::span<const uint8_t> new_key, std::span<const uint8_t> new_val) {
    std::vector<std::pair<std::vector<uint8_t>, std::vector<uint8_t>>> cells;
    uint32_t parent_page_num = INVALID_PAGE;
    {
        const Page& old_page = pager_.get_page(old_page_num);
        const uint16_t n = old_page.num_cells();
        parent_page_num = old_page.parent();
        cells.reserve(n + 1);
        for (uint16_t i = 0; i < n; ++i) {
            auto [k, v] = old_page.read_leaf_cell(old_page.cell_offset(i));
            cells.emplace_back(std::vector<uint8_t>(k.begin(), k.end()),
                               std::vector<uint8_t>(v.begin(), v.end()));
        }
    }

    cells.emplace(cells.begin() + insert_idx,
                  std::vector<uint8_t>(new_key.begin(), new_key.end()),
                  std::vector<uint8_t>(new_val.begin(), new_val.end()));

    const size_t mid = cells.size() / 2;
    const std::vector<uint8_t> median_key = cells[mid].first;

    const uint32_t new_page_num = pager_.allocate_page();

    {
        Page& old_page = pager_.get_page_mut(old_page_num);
        old_page = Page::new_leaf();
        old_page.set_parent(parent_page_num);
        for (size_t i = 0; i < mid; ++i) {
            const uint16_t idx = old_page.num_cells();
            old_page.insert_leaf_cell(idx, cells[i].first, cells[i].second);
        }
    }

    {
        Page& new_page = pager_.get_page_mut(new_page_num);
        new_page = Page::new_leaf();
        new_page.set_parent(parent_page_num);
        for (size_t i = mid; i < cells.size(); ++i) {
            const uint16_t idx = new_page.num_cells();
            new_page.insert_leaf_cell(idx, cells[i].first, cells[i].second);
        }
    }

    insert_into_parent(old_page_num, median_key, new_page_num);
}

void BTree::insert_into_parent(uint32_t left_child, std::span<const uint8_t> key, uint32_t right_child) {
    const uint32_t parent = pager_.get_page(left_child).parent();

    if (parent == INVALID_PAGE) {
        const uint32_t new_root = pager_.allocate_page();
        {
            Page& root_pg = pager_.get_page_mut(new_root);
            root_pg = Page::new_internal();
            root_pg.insert_internal_cell(0, left_child, key);
            root_pg.set_right_child(right_child);
        }
        pager_.get_page_mut(left_child).set_parent(new_root);
        pager_.get_page_mut(right_child).set_parent(new_root);
        root_page = new_root;
        return;
    }

    uint16_t n = 0;
    uint16_t insert_idx = 0;
    {
        const Page& page = pager_.get_page(parent);
        n = page.num_cells();
        insert_idx = n;
        for (uint16_t i = 0; i < n; ++i) {
            auto [_, k] = page.read_internal_cell(page.cell_offset(i));
            if (compare_bytes(key, k) < 0) {
                insert_idx = i;
                break;
            }
        }
    }

    {
        Page& page = pager_.get_page_mut(parent);
        if (insert_idx < n) {
            if (page.insert_internal_cell(insert_idx, left_child, key)) {
                const uint16_t next_off = page.cell_offset(insert_idx + 1);
                page.write_u32_le(next_off, right_child);
                pager_.get_page_mut(right_child).set_parent(parent);
                return;
            }
        } else {
            const uint32_t old_right = page.right_child();
            if (page.insert_internal_cell(insert_idx, old_right, key)) {
                page.set_right_child(right_child);
                pager_.get_page_mut(right_child).set_parent(parent);
                return;
            }
        }
    }

    split_internal(parent, insert_idx, left_child, key, right_child);
}

void BTree::split_internal(uint32_t page_num, uint16_t insert_idx,
                           uint32_t left_child, std::span<const uint8_t> key, uint32_t right_child) {
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> cells;
    uint32_t old_right = INVALID_PAGE;
    uint32_t parent_of_this = INVALID_PAGE;

    {
        const Page& page = pager_.get_page(page_num);
        const uint16_t n = page.num_cells();
        old_right = page.right_child();
        parent_of_this = page.parent();
        cells.reserve(n + 1);
        for (uint16_t i = 0; i < n; ++i) {
            auto [child, k] = page.read_internal_cell(page.cell_offset(i));
            cells.emplace_back(child, std::vector<uint8_t>(k.begin(), k.end()));
        }
    }

    uint32_t rightmost = old_right;
    if (insert_idx < cells.size()) {
        cells[insert_idx].first = right_child;
        cells.emplace(cells.begin() + insert_idx,
                      left_child, std::vector<uint8_t>(key.begin(), key.end()));
    } else {
        cells.emplace_back(left_child, std::vector<uint8_t>(key.begin(), key.end()));
        rightmost = right_child;
    }

    const size_t mid = cells.size() / 2;
    const std::vector<uint8_t> median_key = cells[mid].second;
    const uint32_t left_right_child = cells[mid].first;

    const uint32_t new_page_num = pager_.allocate_page();

    {
        Page& old_page = pager_.get_page_mut(page_num);
        old_page = Page::new_internal();
        old_page.set_parent(parent_of_this);
        for (size_t i = 0; i < mid; ++i) {
            const uint16_t idx = old_page.num_cells();
            old_page.insert_internal_cell(idx, cells[i].first, cells[i].second);
        }
        old_page.set_right_child(left_right_child);
    }

    {
        Page& new_page = pager_.get_page_mut(new_page_num);
        new_page = Page::new_internal();
        new_page.set_parent(parent_of_this);
        for (size_t i = mid + 1; i < cells.size(); ++i) {
            const uint16_t idx = new_page.num_cells();
            new_page.insert_internal_cell(idx, cells[i].first, cells[i].second);
        }
        new_page.set_right_child(rightmost);
    }

    for (size_t i = 0; i < mid; ++i) {
        pager_.get_page_mut(cells[i].first).set_parent(page_num);
    }
    pager_.get_page_mut(left_right_child).set_parent(page_num);

    for (size_t i = mid + 1; i < cells.size(); ++i) {
        pager_.get_page_mut(cells[i].first).set_parent(new_page_num);
    }
    pager_.get_page_mut(rightmost).set_parent(new_page_num);

    insert_into_parent(page_num, median_key, new_page_num);
}

bool BTree::remove(std::span<const uint8_t> key) {
    const uint32_t leaf = find_leaf(root_page, key);
    std::optional<uint16_t> found_idx;
    {
        const Page& page = pager_.get_page(leaf);
        const uint16_t n = page.num_cells();
        for (uint16_t i = 0; i < n; ++i) {
            auto [k, _] = page.read_leaf_cell(page.cell_offset(i));
            if (compare_bytes(k, key) == 0) {
                found_idx = i;
                break;
            }
        }
    }

    if (!found_idx.has_value()) {
        return false;
    }
    pager_.get_page_mut(leaf).delete_cell(*found_idx);
    return true;
}

std::vector<std::pair<std::vector<uint8_t>, std::vector<uint8_t>>> BTree::scan() {
    std::vector<std::pair<std::vector<uint8_t>, std::vector<uint8_t>>> results;
    scan_page(root_page, results);
    return results;
}

void BTree::scan_page(uint32_t page_num,
                      std::vector<std::pair<std::vector<uint8_t>, std::vector<uint8_t>>>& results) {
    std::vector<uint32_t> children;
    uint32_t right = INVALID_PAGE;
    PageType pt = PageType::Leaf;

    {
        const Page& page = pager_.get_page(page_num);
        pt = page.page_type();
        if (pt == PageType::Leaf) {
            const uint16_t n = page.num_cells();
            for (uint16_t i = 0; i < n; ++i) {
                auto [k, v] = page.read_leaf_cell(page.cell_offset(i));
                results.emplace_back(std::vector<uint8_t>(k.begin(), k.end()),
                                     std::vector<uint8_t>(v.begin(), v.end()));
            }
            return;
        }
        const uint16_t n = page.num_cells();
        children.reserve(n);
        for (uint16_t i = 0; i < n; ++i) {
            auto [child, _] = page.read_internal_cell(page.cell_offset(i));
            children.push_back(child);
        }
        right = page.right_child();
    }

    for (uint32_t child : children) {
        scan_page(child, results);
    }
    if (right != INVALID_PAGE) {
        scan_page(right, results);
    }
}

}  // namespace minidb::storage
