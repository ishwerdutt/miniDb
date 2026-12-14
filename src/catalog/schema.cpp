#include "minidb/catalog/schema.hpp"

#include <algorithm>
#include <cctype>

#include "minidb/error.hpp"
#include "minidb/storage/btree.hpp"
#include "minidb/storage/page.hpp"

namespace minidb::catalog {

namespace {

std::string to_upper_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

std::vector<uint8_t> to_key_bytes(const std::string& name) {
    const std::string upper = to_upper_ascii(name);
    return std::vector<uint8_t>(upper.begin(), upper.end());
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

std::vector<uint8_t> TableSchema::serialize() const {
    std::vector<uint8_t> buf;

    append_u16_le(buf, static_cast<uint16_t>(name.size()));
    buf.insert(buf.end(), name.begin(), name.end());

    append_u32_le(buf, root_page);
    append_u64_le(buf, auto_increment_next);
    append_u16_le(buf, static_cast<uint16_t>(columns.size()));

    for (const auto& col : columns) {
        append_u16_le(buf, static_cast<uint16_t>(col.name.size()));
        buf.insert(buf.end(), col.name.begin(), col.name.end());
        buf.push_back(data_type_tag(col.data_type));
        buf.push_back(col.is_primary_key ? 1 : 0);
        buf.push_back(col.is_nullable ? 1 : 0);
        buf.push_back(col.is_autoincrement ? 1 : 0);
    }
    return buf;
}

TableSchema TableSchema::deserialize(std::span<const uint8_t> data) {
    size_t off = 0;
    if (off + 2 > data.size()) throw DbError::storage("Schema data too short");
    const size_t name_len = read_u16_le(data, off);
    off += 2;
    if (off + name_len > data.size()) throw DbError::storage("Schema data too short");
    std::string table_name(reinterpret_cast<const char*>(data.data() + off), name_len);
    off += name_len;

    if (off + 4 > data.size()) throw DbError::storage("Schema data too short");
    const uint32_t rpage = read_u32_le(data, off);
    off += 4;

    try {
        return deserialize_new_format(data, table_name, rpage, off);
    } catch (const DbError&) {
        return deserialize_old_format(data, table_name, rpage, off);
    }
}

TableSchema TableSchema::deserialize_new_format(std::span<const uint8_t> data,
                                                const std::string& name,
                                                uint32_t root_page,
                                                size_t off) {
    if (off + 10 > data.size()) throw DbError::storage("Too short for new format");
    const uint64_t auto_inc = read_u64_le(data, off);
    off += 8;
    const size_t num_cols = read_u16_le(data, off);
    off += 2;

    std::vector<Column> cols;
    cols.reserve(num_cols);
    for (size_t i = 0; i < num_cols; ++i) {
        if (off + 2 > data.size()) throw DbError::storage("Truncated column");
        const size_t col_len = read_u16_le(data, off);
        off += 2;
        if (off + col_len + 4 > data.size()) {
            throw DbError::storage("Truncated column name/flags");
        }
        std::string col_name(reinterpret_cast<const char*>(data.data() + off), col_len);
        off += col_len;

        const DataType dt = data_type_from_tag(data[off++]);
        const bool is_pk = data[off++] != 0;
        const bool is_null = data[off++] != 0;
        const bool is_auto = data[off++] != 0;

        cols.push_back(Column{std::move(col_name), dt, is_pk, is_null, is_auto});
    }

    if (off != data.size()) {
        throw DbError::storage("Trailing bytes in new format");
    }

    return TableSchema{name, std::move(cols), root_page, auto_inc};
}

TableSchema TableSchema::deserialize_old_format(std::span<const uint8_t> data,
                                                const std::string& name,
                                                uint32_t root_page,
                                                size_t off) {
    if (off + 2 > data.size()) throw DbError::storage("Too short for old format");
    const size_t num_cols = read_u16_le(data, off);
    off += 2;

    std::vector<Column> cols;
    cols.reserve(num_cols);
    for (size_t i = 0; i < num_cols; ++i) {
        if (off + 2 > data.size()) throw DbError::storage("Truncated column");
        const size_t col_len = read_u16_le(data, off);
        off += 2;
        if (off + col_len + 3 > data.size()) {
            throw DbError::storage("Truncated column name/flags");
        }
        std::string col_name(reinterpret_cast<const char*>(data.data() + off), col_len);
        off += col_len;

        const DataType dt = data_type_from_tag(data[off++]);
        const bool is_pk = data[off++] != 0;
        const bool is_null = data[off++] != 0;

        cols.push_back(Column{std::move(col_name), dt, is_pk, is_null, false});
    }

    if (off != data.size()) {
        throw DbError::storage("Trailing bytes in old format");
    }

    return TableSchema{name, std::move(cols), root_page, 0};
}

std::optional<size_t> TableSchema::primary_key_index() const {
    for (size_t i = 0; i < columns.size(); ++i) {
        if (columns[i].is_primary_key) return i;
    }
    return std::nullopt;
}

std::optional<size_t> TableSchema::column_index(const std::string& col_name) const {
    const std::string target = to_upper_ascii(col_name);
    for (size_t i = 0; i < columns.size(); ++i) {
        if (to_upper_ascii(columns[i].name) == target) return i;
    }
    return std::nullopt;
}

bool TableSchema::has_autoincrement() const {
    return std::any_of(columns.begin(), columns.end(), [](const Column& c) {
        return c.is_primary_key && c.is_autoincrement;
    });
}

void Catalog::initialize(storage::Pager& pager) {
    if (pager.catalog_root_page == 0) {
        const uint32_t page_num = pager.allocate_page();
        pager.get_page_mut(page_num) = storage::Page::new_leaf();
        pager.catalog_root_page = page_num;
    }
}

void Catalog::create_table(storage::Pager& pager, const TableSchema& schema) {
    if (get_table(pager, schema.name).has_value()) {
        throw DbError::duplicate_table(schema.name);
    }

    storage::BTree tree(pager, pager.catalog_root_page);
    tree.insert(to_key_bytes(schema.name), schema.serialize());
    pager.catalog_root_page = tree.root_page;
}

std::optional<TableSchema> Catalog::get_table(storage::Pager& pager, const std::string& name) {
    storage::BTree tree(pager, pager.catalog_root_page);
    auto found = tree.find(to_key_bytes(name));
    if (!found.has_value()) return std::nullopt;
    return TableSchema::deserialize(*found);
}

void Catalog::update_table(storage::Pager& pager, const TableSchema& schema) {
    auto key = to_key_bytes(schema.name);
    {
        storage::BTree tree(pager, pager.catalog_root_page);
        tree.remove(key);
        pager.catalog_root_page = tree.root_page;
    }
    {
        storage::BTree tree(pager, pager.catalog_root_page);
        tree.insert(std::move(key), schema.serialize());
        pager.catalog_root_page = tree.root_page;
    }
}

bool Catalog::drop_table(storage::Pager& pager, const std::string& name) {
    storage::BTree tree(pager, pager.catalog_root_page);
    const bool deleted = tree.remove(to_key_bytes(name));
    pager.catalog_root_page = tree.root_page;
    return deleted;
}

std::vector<std::string> Catalog::list_tables(storage::Pager& pager) {
    storage::BTree tree(pager, pager.catalog_root_page);
    auto entries = tree.scan();
    std::vector<std::string> names;
    names.reserve(entries.size());
    for (const auto& [_, v] : entries) {
        names.push_back(TableSchema::deserialize(v).name);
    }
    return names;
}

}  // namespace minidb::catalog
