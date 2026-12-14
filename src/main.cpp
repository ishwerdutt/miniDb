#include <cctype>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "minidb/database.hpp"
#include "minidb/error.hpp"

namespace {

const char* BANNER = R"(
  +------------------------------------------------------+
  |             MiniDB - Relational Engine               |
  |        A Mini SQLite-like Database in C++20          |
  +------------------------------------------------------+
)";

std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

std::vector<std::string> split_ws(const std::string& s) {
    std::istringstream iss(s);
    std::vector<std::string> out;
    std::string tok;
    while (iss >> tok) out.push_back(tok);
    return out;
}

std::string repeat_str(const std::string& pat, size_t count) {
    std::string out;
    out.reserve(pat.size() * count);
    for (size_t i = 0; i < count; ++i) out += pat;
    return out;
}

size_t utf8_width(const std::string& s) {
    size_t count = 0;
    for (unsigned char c : s) {
        if ((c & 0xC0) != 0x80) ++count;
    }
    return count;
}

std::string pad_right(const std::string& s, size_t width) {
    const size_t w = utf8_width(s);
    if (w >= width) return s;
    return s + std::string(width - w, ' ');
}

void display_result(const minidb::engine::ExecutionResult& result) {
    if (const auto* r = std::get_if<minidb::engine::ResultCreated>(&result)) {
        std::cout << "  Table '" << r->table_name << "' created.\n";
    } else if (const auto* r = std::get_if<minidb::engine::ResultInserted>(&result)) {
        std::cout << "  " << r->count << " row(s) inserted.\n";
    } else if (const auto* r = std::get_if<minidb::engine::ResultUpdated>(&result)) {
        std::cout << "  " << r->count << " row(s) updated.\n";
    } else if (const auto* r = std::get_if<minidb::engine::ResultDeleted>(&result)) {
        std::cout << "  " << r->count << " row(s) deleted.\n";
    } else if (const auto* r = std::get_if<minidb::engine::ResultDropped>(&result)) {
        std::cout << "  Table '" << r->table_name << "' dropped.\n";
    } else if (const auto* r = std::get_if<minidb::engine::ResultAltered>(&result)) {
        std::cout << "  Table '" << r->table_name << "' altered.\n";
    } else if (std::holds_alternative<minidb::engine::ResultExecuted>(result)) {
        std::cout << "  Statement executed.\n";
    } else if (const auto* r = std::get_if<minidb::engine::ResultSelected>(&result)) {
        if (r->rows.empty()) {
            std::cout << "  (0 rows)\n";
            return;
        }
        std::vector<size_t> widths;
        widths.reserve(r->columns.size());
        for (const auto& c : r->columns) widths.push_back(utf8_width(c));
        for (const auto& row : r->rows) {
            for (size_t i = 0; i < row.size() && i < widths.size(); ++i) {
                widths[i] = std::max(widths[i], utf8_width(row[i].to_string()));
            }
        }

        auto draw_border = [&](const char* left, const char* mid, const char* right) {
            std::cout << left;
            for (size_t i = 0; i < widths.size(); ++i) {
                if (i > 0) std::cout << mid;
                std::cout << repeat_str("-", widths[i] + 2);
            }
            std::cout << right << "\n";
        };

        draw_border("+", "+", "+");
        std::cout << "|";
        for (size_t i = 0; i < r->columns.size(); ++i) {
            std::cout << " " << pad_right(r->columns[i], widths[i]) << " |";
        }
        std::cout << "\n";
        draw_border("+", "+", "+");

        for (const auto& row : r->rows) {
            std::cout << "|";
            for (size_t i = 0; i < row.size() && i < widths.size(); ++i) {
                std::cout << " " << pad_right(row[i].to_string(), widths[i]) << " |";
            }
            std::cout << "\n";
        }
        draw_border("+", "+", "+");
        std::cout << "  (" << r->rows.size() << " row" << (r->rows.size() == 1 ? "" : "s") << ")\n";
    }
}

void print_help() {
    std::cout << "  Meta-commands:\n"
              << "    .open <file>      Open/create a database file\n"
              << "    .tables           List all tables\n"
              << "    .schema <tbl>     Show CREATE TABLE for <tbl>\n"
              << "    .import <csv> <t> Import CSV file <csv> into table <t>\n"
              << "    .export <t> <csv> Export table <t> to CSV file <csv>\n"
              << "    .dump [tbl]       Dump table schema and inserts (all if omitted)\n"
              << "    .count <tbl>      Get quick row count for <tbl>\n"
              << "    .exit             Exit the REPL\n"
              << "    .help             Show this help\n\n"
              << "  SQL commands:\n"
              << "    CREATE TABLE, DROP TABLE, ALTER TABLE, INSERT, SELECT, UPDATE, DELETE\n"
              << "    BEGIN, COMMIT, ROLLBACK\n"
              << "    End SQL statements with a semicolon (;)\n\n";
}

bool handle_meta_command(const std::string& input, minidb::Database& db) {
    const auto parts = split_ws(input);
    if (parts.empty()) return false;
    const std::string& cmd = parts[0];

    try {
        if (cmd == ".exit" || cmd == ".quit") {
            std::cout << "Goodbye!\n";
            return true;
        } else if (cmd == ".help") {
            print_help();
        } else if (cmd == ".open") {
            if (parts.size() < 2) {
                std::cerr << "Usage: .open <database_path>\n";
            } else {
                db = minidb::Database::open(parts[1]);
                std::cout << "  Database opened: " << parts[1] << "\n";
            }
        } else if (cmd == ".tables") {
            const auto tables = db.list_tables();
            if (tables.empty()) {
                std::cout << "  (no tables)\n";
            } else {
                for (const auto& t : tables) std::cout << "  " << t << "\n";
            }
        } else if (cmd == ".schema") {
            if (parts.size() < 2) std::cerr << "Usage: .schema <table_name>\n";
            else std::cout << db.table_schema(parts[1]) << "\n";
        } else if (cmd == ".import") {
            if (parts.size() < 3) std::cerr << "Usage: .import <csv_file> <table_name>\n";
            else std::cout << "  " << db.import_csv(parts[2], parts[1]) << " row(s) imported.\n";
        } else if (cmd == ".export") {
            if (parts.size() < 3) std::cerr << "Usage: .export <table_name> <csv_file>\n";
            else std::cout << "  " << db.export_csv(parts[1], parts[2]) << " row(s) exported.\n";
        } else if (cmd == ".dump") {
            if (parts.size() >= 2) {
                std::cout << db.dump_table(parts[1]);
            } else {
                for (const auto& t : db.list_tables()) std::cout << db.dump_table(t);
            }
        } else if (cmd == ".count") {
            if (parts.size() < 2) std::cerr << "Usage: .count <table_name>\n";
            else std::cout << "  " << db.row_count(parts[1]) << " row(s) in '" << parts[1] << "'\n";
        } else {
            std::cerr << "Unknown command: " << cmd << ". Type .help\n";
        }
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
    }
    return false;
}

}  // namespace

int main(int argc, char* argv[]) {
    const std::string db_path = argc > 1 ? argv[1] : "mini.db";

    std::cout << BANNER << "\n"
              << "  Version 0.1.0\n"
              << "  Database: " << db_path << "\n"
              << "  Type .help for usage information.\n\n";

    minidb::Database db = [&]() {
        try {
            return minidb::Database::open(db_path);
        } catch (const std::exception& e) {
            std::cerr << "Error opening database: " << e.what() << "\n";
            std::exit(1);
        }
    }();

    std::string sql_buffer;
    std::string line;
    while (true) {
        std::cout << (sql_buffer.empty() ? "minidb> " : "   ... ") << std::flush;
        if (!std::getline(std::cin, line)) {
            std::cout << "Goodbye!\n";
            break;
        }
        const std::string trimmed = trim(line);
        if (trimmed.empty()) {
            if (!sql_buffer.empty()) sql_buffer += "\n" + line;
            continue;
        }
        if (trimmed.front() == '.' && sql_buffer.empty()) {
            if (handle_meta_command(trimmed, db)) break;
        } else {
            if (!sql_buffer.empty()) sql_buffer.push_back('\n');
            sql_buffer += line;
            if (trim(sql_buffer).back() == ';') {
                try {
                    display_result(db.execute_sql(sql_buffer));
                } catch (const std::exception& e) {
                    std::cerr << "Error: " << e.what() << "\n";
                }
                sql_buffer.clear();
            }
        }
    }
    return 0;
}
