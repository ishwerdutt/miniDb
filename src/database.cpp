#include "minidb/database.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

#include "minidb/catalog/schema.hpp"
#include "minidb/error.hpp"
#include "minidb/sql/parser.hpp"
#include "minidb/sql/tokenizer.hpp"
#include "minidb/storage/btree.hpp"

namespace minidb {

namespace {

std::string to_upper_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

std::string trim_ascii(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

std::string replace_all(std::string str, const std::string& from, const std::string& to) {
    size_t pos = 0;
    while ((pos = str.find(from, pos)) != std::string::npos) {
        str.replace(pos, from.size(), to);
        pos += to.size();
    }
    return str;
}

std::vector<std::string> parse_csv_line(const std::string& line) {
    std::vector<std::string> fields;
    std::string current;
    bool in_quotes = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (c == '"') {
            if (in_quotes && i + 1 < line.size() && line[i + 1] == '"') {
                current.push_back('"');
                ++i;
            } else {
                in_quotes = !in_quotes;
            }
        } else if (c == ',' && !in_quotes) {
            fields.push_back(trim_ascii(current));
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    fields.push_back(trim_ascii(current));
    return fields;
}

}  // namespace

Database Database::open(const std::filesystem::path& path) {
    storage::Pager pager = storage::Pager::open(path);
    catalog::Catalog::initialize(pager);
    pager.flush();
    return Database(std::move(pager));
}

engine::ExecutionResult Database::execute_sql(const std::string& sql) {
    auto tokens = sql::Tokenizer(sql).tokenize();
    auto stmt = sql::Parser(std::move(tokens)).parse();
    engine::Executor executor(pager_);
    return executor.execute(stmt);
}

std::vector<std::string> Database::list_tables() {
    return catalog::Catalog::list_tables(pager_);
}

std::string Database::table_schema(const std::string& name) {
    auto schema = catalog::Catalog::get_table(pager_, name);
    if (!schema.has_value()) throw DbError::table_not_found(name);

    std::string out = "CREATE TABLE " + schema->name + " (\n";
    for (size_t i = 0; i < schema->columns.size(); ++i) {
        const auto& col = schema->columns[i];
        out += "  " + col.name + " " + data_type_to_string(col.data_type);
        if (col.is_primary_key) {
            out += " PRIMARY KEY";
            if (col.is_autoincrement) out += " AUTOINCREMENT";
        }
        if (!col.is_nullable && !col.is_primary_key) {
            out += " NOT NULL";
        }
        if (i + 1 < schema->columns.size()) out += ",";
        out += "\n";
    }
    out += ");";
    return out;
}

void Database::flush() {
    pager_.flush();
}

size_t Database::import_csv(const std::string& table_name, const std::filesystem::path& csv_path) {
    auto schema_opt = catalog::Catalog::get_table(pager_, table_name);
    if (!schema_opt.has_value()) throw DbError::table_not_found(table_name);
    catalog::TableSchema updated_schema = *schema_opt;

    std::ifstream file(csv_path);
    if (!file) throw DbError::io("Failed to open CSV file: " + csv_path.string());

    std::string header_line;
    if (!std::getline(file, header_line)) {
        throw DbError::execution("CSV file is empty");
    }
    if (!header_line.empty() && header_line.back() == '\r') header_line.pop_back();
    const auto csv_cols = parse_csv_line(header_line);

    std::vector<size_t> col_indices;
    col_indices.reserve(csv_cols.size());
    for (const auto& col_name : csv_cols) {
        auto idx = updated_schema.column_index(col_name);
        if (!idx.has_value()) throw DbError::column_not_found(col_name);
        col_indices.push_back(*idx);
    }

    size_t inserted = 0;
    const bool was_in_tx = pager_.in_transaction;
    if (!was_in_tx) pager_.begin_transaction();

    try {
        std::string line;
        while (std::getline(file, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (trim_ascii(line).empty()) continue;

            const auto fields = parse_csv_line(line);
            if (fields.size() != csv_cols.size()) {
                throw DbError::execution("CSV line field count mismatch: expected " +
                                         std::to_string(csv_cols.size()) + ", got " +
                                         std::to_string(fields.size()));
            }

            std::vector<Value> values(updated_schema.columns.size(), Value::null());
            for (size_t i = 0; i < col_indices.size(); ++i) {
                const size_t schema_idx = col_indices[i];
                const std::string& field_str = fields[i];
                if (to_upper_ascii(field_str) == "NULL" || field_str.empty()) {
                    values[schema_idx] = Value::null();
                } else {
                    const DataType dt = updated_schema.columns[schema_idx].data_type;
                    if (dt == DataType::Integer) {
                        size_t parsed = 0;
                        int64_t v = 0;
                        try {
                            v = std::stoll(field_str, &parsed, 10);
                        } catch (...) {
                            throw DbError::execution("Invalid integer: '" + field_str + "'");
                        }
                        if (parsed != field_str.size()) {
                            throw DbError::execution("Invalid integer: '" + field_str + "'");
                        }
                        values[schema_idx] = Value::integer(v);
                    } else if (dt == DataType::Real) {
                        size_t parsed = 0;
                        double v = 0.0;
                        try {
                            v = std::stod(field_str, &parsed);
                        } catch (...) {
                            throw DbError::execution("Invalid real: '" + field_str + "'");
                        }
                        if (parsed != field_str.size()) {
                            throw DbError::execution("Invalid real: '" + field_str + "'");
                        }
                        values[schema_idx] = Value::real(v);
                    } else if (dt == DataType::Text) {
                        values[schema_idx] = Value::text(field_str);
                    } else {
                        const std::string up = to_upper_ascii(field_str);
                        if (up == "TRUE" || up == "1" || up == "T") {
                            values[schema_idx] = Value::boolean(true);
                        } else if (up == "FALSE" || up == "0" || up == "F") {
                            values[schema_idx] = Value::boolean(false);
                        } else {
                            throw DbError::execution("Invalid boolean: '" + field_str + "'");
                        }
                    }
                }
            }

            bool schema_changed = false;
            if (auto pk_idx = updated_schema.primary_key_index(); pk_idx.has_value()) {
                if (updated_schema.columns[*pk_idx].is_autoincrement && values[*pk_idx].is_null()) {
                    const uint64_t next_val = updated_schema.auto_increment_next == 0
                                                  ? 1
                                                  : updated_schema.auto_increment_next;
                    values[*pk_idx] = Value::integer(static_cast<int64_t>(next_val));
                    updated_schema.auto_increment_next = next_val + 1;
                    schema_changed = true;
                }
            }

            for (size_t i = 0; i < updated_schema.columns.size(); ++i) {
                if (!updated_schema.columns[i].is_nullable && values[i].is_null()) {
                    throw DbError::execution("Column '" + updated_schema.columns[i].name + "' cannot be NULL");
                }
            }

            Row row(std::move(values));
            std::vector<uint8_t> row_bytes = row.serialize();
            std::vector<uint8_t> key = updated_schema.primary_key_index().has_value()
                                           ? row.values[*updated_schema.primary_key_index()].serialize()
                                           : row_bytes;

            const uint32_t old_root = updated_schema.root_page;
            storage::BTree tree(pager_, old_root);
            tree.insert(std::move(key), std::move(row_bytes));
            if (tree.root_page != old_root) {
                updated_schema.root_page = tree.root_page;
                schema_changed = true;
            }
            if (schema_changed) {
                catalog::Catalog::update_table(pager_, updated_schema);
            }
            ++inserted;
        }
    } catch (...) {
        if (!was_in_tx && pager_.in_transaction) {
            try {
                pager_.rollback_transaction();
            } catch (...) {
            }
        }
        throw;
    }

    if (!was_in_tx) pager_.commit_transaction();
    return inserted;
}

size_t Database::export_csv(const std::string& table_name, const std::filesystem::path& csv_path) {
    auto schema = catalog::Catalog::get_table(pager_, table_name);
    if (!schema.has_value()) throw DbError::table_not_found(table_name);

    std::ofstream file(csv_path, std::ios::trunc);
    if (!file) throw DbError::io("Failed to create CSV file: " + csv_path.string());

    for (size_t i = 0; i < schema->columns.size(); ++i) {
        if (i > 0) file << ",";
        file << schema->columns[i].name;
    }
    file << "\n";

    storage::BTree tree(pager_, schema->root_page);
    auto entries = tree.scan();
    size_t count = 0;
    for (const auto& [_, row_bytes] : entries) {
        Row row = Row::deserialize(row_bytes);
        for (size_t i = 0; i < row.values.size(); ++i) {
            if (i > 0) file << ",";
            const Value& v = row.values[i];
            if (v.is_null()) {
                // empty
            } else if (v.is_text()) {
                file << "\"" << replace_all(v.as_text(), "\"", "\"\"") << "\"";
            } else {
                file << v.to_string();
            }
        }
        file << "\n";
        ++count;
    }
    return count;
}

std::string Database::dump_table(const std::string& table_name) {
    auto schema = catalog::Catalog::get_table(pager_, table_name);
    if (!schema.has_value()) throw DbError::table_not_found(table_name);

    std::string out = table_schema(table_name) + "\n";

    storage::BTree tree(pager_, schema->root_page);
    auto entries = tree.scan();

    std::string cols_joined;
    for (size_t i = 0; i < schema->columns.size(); ++i) {
        if (i > 0) cols_joined += ", ";
        cols_joined += schema->columns[i].name;
    }

    for (const auto& [_, row_bytes] : entries) {
        Row row = Row::deserialize(row_bytes);
        std::string vals_joined;
        for (size_t i = 0; i < row.values.size(); ++i) {
            if (i > 0) vals_joined += ", ";
            const Value& v = row.values[i];
            if (v.is_null()) {
                vals_joined += "NULL";
            } else if (v.is_boolean()) {
                vals_joined += to_upper_ascii(v.to_string());
            } else if (v.is_text()) {
                vals_joined += "'" + replace_all(v.as_text(), "'", "''") + "'";
            } else {
                vals_joined += v.to_string();
            }
        }
        out += "INSERT INTO " + table_name + " (" + cols_joined + ") VALUES (" + vals_joined + ");\n";
    }
    return out;
}

size_t Database::row_count(const std::string& table_name) {
    auto schema = catalog::Catalog::get_table(pager_, table_name);
    if (!schema.has_value()) throw DbError::table_not_found(table_name);
    storage::BTree tree(pager_, schema->root_page);
    return tree.scan().size();
}

}  // namespace minidb
