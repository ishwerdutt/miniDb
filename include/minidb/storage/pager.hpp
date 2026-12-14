#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <unordered_map>

#include "minidb/storage/page.hpp"

namespace minidb::storage {

/// Manages the database file, an in-memory page cache, and transaction rollback snapshots.
class Pager {
public:
    uint32_t total_pages = 0;
    uint32_t catalog_root_page = 0;
    bool in_transaction = false;

    static Pager open(const std::filesystem::path& path);

    Pager(Pager&&) noexcept = default;
    Pager& operator=(Pager&&) noexcept = default;
    Pager(const Pager&) = delete;
    Pager& operator=(const Pager&) = delete;

    const Page& get_page(uint32_t page_num);
    Page& get_page_mut(uint32_t page_num);
    uint32_t allocate_page();
    void flush();

    void begin_transaction();
    void commit_transaction();
    void rollback_transaction();

private:
    explicit Pager(std::fstream file) : file_(std::move(file)) {}

    void read_file_header();
    void write_file_header();
    void load_page(uint32_t page_num);

    std::fstream file_;
    std::unordered_map<uint32_t, Page> cache_;
    std::unordered_map<uint32_t, bool> dirty_;
    std::unordered_map<uint32_t, Page> journal_;
    uint32_t journal_total_pages_ = 0;
    uint32_t journal_catalog_root_ = 0;
};

}  // namespace minidb::storage
