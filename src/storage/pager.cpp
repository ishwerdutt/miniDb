#include "minidb/storage/pager.hpp"

#include <array>
#include <cstring>

#include "minidb/error.hpp"

namespace minidb::storage {

namespace {

constexpr std::array<uint8_t, 8> MAGIC = {'M', 'i', 'n', 'i', 'D', 'B', 0x00, 0x01};
constexpr size_t FILE_HEADER_SIZE = 100;

void write_u32_le(uint8_t* dst, uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        dst[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFF);
    }
}

uint32_t read_u32_le(const uint8_t* src) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        v |= static_cast<uint32_t>(src[i]) << (8 * i);
    }
    return v;
}

}  // namespace

Pager Pager::open(const std::filesystem::path& path) {
    std::error_code ec;
    const bool exists = std::filesystem::exists(path, ec) &&
                        std::filesystem::file_size(path, ec) > 0;

    if (!exists) {
        if (path.has_parent_path()) {
            std::filesystem::create_directories(path.parent_path(), ec);
        }
        std::ofstream create_stream(path, std::ios::binary | std::ios::trunc);
        if (!create_stream) {
            throw DbError::io("Failed to create database file: " + path.string());
        }
    }

    std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary);
    if (!file) {
        throw DbError::io("Failed to open database file: " + path.string());
    }

    Pager pager(std::move(file));
    if (exists) {
        pager.read_file_header();
    } else {
        pager.total_pages = 1;
        pager.catalog_root_page = 0;
        pager.cache_.emplace(0, Page::new_leaf());
        pager.dirty_[0] = true;
        pager.write_file_header();
        pager.flush();
    }
    return pager;
}

void Pager::read_file_header() {
    file_.clear();
    file_.seekg(0, std::ios::beg);
    std::array<uint8_t, FILE_HEADER_SIZE> buf{};
    file_.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    if (!file_) {
        throw DbError::io("Failed to read database file header");
    }

    if (!std::equal(MAGIC.begin(), MAGIC.end(), buf.begin())) {
        throw DbError::storage("Invalid database file (bad magic)");
    }

    const uint32_t page_size = read_u32_le(buf.data() + 8);
    if (page_size != PAGE_SIZE) {
        throw DbError::storage("Page size mismatch: file has " + std::to_string(page_size) +
                               ", expected " + std::to_string(PAGE_SIZE));
    }

    total_pages = read_u32_le(buf.data() + 12);
    catalog_root_page = read_u32_le(buf.data() + 16);
}

void Pager::write_file_header() {
    std::array<uint8_t, FILE_HEADER_SIZE> header{};
    std::copy(MAGIC.begin(), MAGIC.end(), header.begin());
    write_u32_le(header.data() + 8, static_cast<uint32_t>(PAGE_SIZE));
    write_u32_le(header.data() + 12, total_pages);
    write_u32_le(header.data() + 16, catalog_root_page);

    file_.clear();
    file_.seekp(0, std::ios::beg);
    file_.write(reinterpret_cast<const char*>(header.data()),
                static_cast<std::streamsize>(header.size()));
    if (!file_) {
        throw DbError::io("Failed to write database file header");
    }
}

const Page& Pager::get_page(uint32_t page_num) {
    if (!cache_.contains(page_num)) {
        load_page(page_num);
    }
    return cache_.at(page_num);
}

Page& Pager::get_page_mut(uint32_t page_num) {
    if (!cache_.contains(page_num)) {
        load_page(page_num);
    }
    if (in_transaction && !journal_.contains(page_num)) {
        journal_.emplace(page_num, cache_.at(page_num));
    }
    dirty_[page_num] = true;
    return cache_.at(page_num);
}

uint32_t Pager::allocate_page() {
    const uint32_t page_num = total_pages;
    total_pages += 1;
    cache_.emplace(page_num, Page::new_leaf());
    dirty_[page_num] = true;
    return page_num;
}

void Pager::flush() {
    for (const auto& [page_num, is_dirty] : dirty_) {
        if (!is_dirty) continue;
        auto it = cache_.find(page_num);
        if (it == cache_.end()) continue;

        const std::streamoff offset =
            static_cast<std::streamoff>(page_num) * static_cast<std::streamoff>(PAGE_SIZE);
        file_.clear();
        file_.seekp(offset, std::ios::beg);
        file_.write(reinterpret_cast<const char*>(it->second.data.data()),
                    static_cast<std::streamsize>(PAGE_SIZE));
        if (!file_) {
            throw DbError::io("Failed to write page " + std::to_string(page_num));
        }
    }
    dirty_.clear();
    write_file_header();
    file_.flush();
    if (!file_) {
        throw DbError::io("Failed to flush database file");
    }
}

void Pager::begin_transaction() {
    if (in_transaction) {
        throw DbError::execution("Already in a transaction");
    }
    in_transaction = true;
    journal_.clear();
    journal_total_pages_ = total_pages;
    journal_catalog_root_ = catalog_root_page;
}

void Pager::commit_transaction() {
    if (!in_transaction) {
        throw DbError::execution("No active transaction");
    }
    flush();
    in_transaction = false;
    journal_.clear();
}

void Pager::rollback_transaction() {
    if (!in_transaction) {
        throw DbError::execution("No active transaction");
    }
    for (auto& [page_num, original_page] : journal_) {
        cache_[page_num] = std::move(original_page);
    }
    journal_.clear();
    total_pages = journal_total_pages_;
    catalog_root_page = journal_catalog_root_;
    dirty_.clear();
    in_transaction = false;
    flush();
}

void Pager::load_page(uint32_t page_num) {
    if (page_num >= total_pages) {
        cache_.emplace(page_num, Page::new_leaf());
        return;
    }

    const std::streamoff offset =
        static_cast<std::streamoff>(page_num) * static_cast<std::streamoff>(PAGE_SIZE);
    file_.clear();
    file_.seekg(offset, std::ios::beg);
    Page page;
    file_.read(reinterpret_cast<char*>(page.data.data()),
               static_cast<std::streamsize>(PAGE_SIZE));
    if (!file_) {
        throw DbError::io("Failed to read page " + std::to_string(page_num));
    }
    cache_.emplace(page_num, std::move(page));
}

}  // namespace minidb::storage
