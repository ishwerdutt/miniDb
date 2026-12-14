#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "minidb/storage/pager.hpp"
#include "minidb/types.hpp"

namespace minidb::catalog {

/// Schema information for a single table.
struct TableSchema {
    std::string name;
    std::vector<Column> columns;
    uint32_t root_page = 0;
    uint64_t auto_increment_next = 0;

    std::vector<uint8_t> serialize() const;
    static TableSchema deserialize(std::span<const uint8_t> data);

    std::optional<size_t> primary_key_index() const;
    std::optional<size_t> column_index(const std::string& col_name) const;
    bool has_autoincrement() const;

private:
    static TableSchema deserialize_new_format(std::span<const uint8_t> data,
                                              const std::string& name,
                                              uint32_t root_page,
                                              size_t offset);
    static TableSchema deserialize_old_format(std::span<const uint8_t> data,
                                              const std::string& name,
                                              uint32_t root_page,
                                              size_t offset);
};

/// Manages table schemas in a dedicated B-Tree stored in the database file.
class Catalog {
public:
    static void initialize(storage::Pager& pager);
    static void create_table(storage::Pager& pager, const TableSchema& schema);
    static std::optional<TableSchema> get_table(storage::Pager& pager, const std::string& name);
    static void update_table(storage::Pager& pager, const TableSchema& schema);
    static bool drop_table(storage::Pager& pager, const std::string& name);
    static std::vector<std::string> list_tables(storage::Pager& pager);
};

}  // namespace minidb::catalog
