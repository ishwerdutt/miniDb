#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "minidb/engine/executor.hpp"
#include "minidb/storage/pager.hpp"

namespace minidb {

/// High-level database facade.
class Database {
public:
    static Database open(const std::filesystem::path& path);

    engine::ExecutionResult execute_sql(const std::string& sql);
    std::vector<std::string> list_tables();
    std::string table_schema(const std::string& name);
    void flush();

    size_t import_csv(const std::string& table_name, const std::filesystem::path& csv_path);
    size_t export_csv(const std::string& table_name, const std::filesystem::path& csv_path);
    std::string dump_table(const std::string& table_name);
    size_t row_count(const std::string& table_name);

private:
    explicit Database(storage::Pager pager) : pager_(std::move(pager)) {}
    storage::Pager pager_;
};

}  // namespace minidb
