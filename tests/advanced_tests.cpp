#include <cassert>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "minidb/database.hpp"
#include "minidb/error.hpp"

using namespace minidb;
using namespace minidb::engine;

namespace {

std::filesystem::path temp_db_path(const std::string& name) {
    auto dir = std::filesystem::temp_directory_path() / "minidb_cpp_adv_tests";
    std::filesystem::create_directories(dir);
    return dir / name;
}

const ResultSelected& expect_selected(const ExecutionResult& res) {
    const auto* sel = std::get_if<ResultSelected>(&res);
    assert(sel != nullptr);
    return *sel;
}

void test_autoincrement_and_filtering() {
    auto path = temp_db_path("test_filtering.db");
    std::filesystem::remove(path);

    auto db = Database::open(path);

    db.execute_sql(
        "CREATE TABLE products (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL, stock INTEGER, rating REAL);"
    );

    db.execute_sql("INSERT INTO products (name, stock, rating) VALUES ('Apple iPad', 10, 4.8);");
    db.execute_sql("INSERT INTO products (name, stock, rating) VALUES ('Samsung Galaxy', 15, 4.5);");
    db.execute_sql("INSERT INTO products (name, stock, rating) VALUES ('Apple iPhone', 8, 4.9);");
    db.execute_sql("INSERT INTO products (name, stock, rating) VALUES ('Google Pixel', NULL, 4.2);");

    {
        auto res = db.execute_sql("SELECT name FROM products WHERE name LIKE 'Apple%';");
        const auto& sel = expect_selected(res);
        assert(sel.rows.size() == 2);
        assert(sel.rows[0][0] == Value::text("Apple iPad"));
        assert(sel.rows[1][0] == Value::text("Apple iPhone"));
    }

    {
        auto res = db.execute_sql("SELECT name FROM products WHERE stock BETWEEN 9 AND 16;");
        const auto& sel = expect_selected(res);
        assert(sel.rows.size() == 2);
    }

    {
        auto res = db.execute_sql("SELECT name FROM products WHERE stock IN (8, 15);");
        const auto& sel = expect_selected(res);
        assert(sel.rows.size() == 2);
    }

    {
        auto res = db.execute_sql("SELECT name FROM products WHERE stock IS NULL;");
        const auto& sel = expect_selected(res);
        assert(sel.rows.size() == 1);
        assert(sel.rows[0][0] == Value::text("Google Pixel"));
    }

    std::filesystem::remove(path);
}

void test_aggregates_group_by_having() {
    auto path = temp_db_path("test_aggregates.db");
    std::filesystem::remove(path);

    auto db = Database::open(path);

    db.execute_sql("CREATE TABLE orders (id INTEGER PRIMARY KEY AUTOINCREMENT, category TEXT, amount REAL);");
    db.execute_sql(
        "INSERT INTO orders (category, amount) VALUES ('Tech', 1200.0), ('Tech', 800.0), ('Home', 150.0), ('Tech', 500.0), ('Home', 250.0);"
    );

    {
        auto res = db.execute_sql("SELECT category, COUNT(*), SUM(amount), AVG(amount) FROM orders GROUP BY category;");
        const auto& sel = expect_selected(res);
        assert(sel.rows.size() == 2);

        const std::vector<Value>* tech = nullptr;
        const std::vector<Value>* home = nullptr;
        for (const auto& r : sel.rows) {
            if (r[0] == Value::text("Tech")) tech = &r;
            if (r[0] == Value::text("Home")) home = &r;
        }
        assert(tech != nullptr && home != nullptr);
        assert((*tech)[1] == Value::integer(3));
        assert(std::abs((*tech)[2].as_real() - 2500.0) < 1e-9);
        assert(std::abs((*tech)[3].as_real() - (2500.0 / 3.0)) < 1e-9);

        assert((*home)[1] == Value::integer(2));
        assert(std::abs((*home)[2].as_real() - 400.0) < 1e-9);
    }

    {
        auto res = db.execute_sql("SELECT category FROM orders GROUP BY category HAVING COUNT(*) > 2;");
        const auto& sel = expect_selected(res);
        assert(sel.rows.size() == 1);
        assert(sel.rows[0][0] == Value::text("Tech"));
    }

    std::filesystem::remove(path);
}

void test_distinct_orderby_limit() {
    auto path = temp_db_path("test_sorting.db");
    std::filesystem::remove(path);

    auto db = Database::open(path);

    db.execute_sql("CREATE TABLE data (val INTEGER);");
    db.execute_sql("INSERT INTO data VALUES (10), (20), (10), (30), (20);");

    {
        auto res = db.execute_sql("SELECT DISTINCT val FROM data ORDER BY val ASC;");
        const auto& sel = expect_selected(res);
        assert(sel.rows.size() == 3);
        assert(sel.rows[0][0] == Value::integer(10));
        assert(sel.rows[1][0] == Value::integer(20));
        assert(sel.rows[2][0] == Value::integer(30));
    }

    {
        auto res = db.execute_sql("SELECT DISTINCT val FROM data ORDER BY val DESC LIMIT 2 OFFSET 1;");
        const auto& sel = expect_selected(res);
        assert(sel.rows.size() == 2);
        assert(sel.rows[0][0] == Value::integer(20));
        assert(sel.rows[1][0] == Value::integer(10));
    }

    std::filesystem::remove(path);
}

void test_rollback_journal_transactions() {
    auto path = temp_db_path("test_tx.db");
    std::filesystem::remove(path);

    auto db = Database::open(path);

    db.execute_sql("CREATE TABLE users (name TEXT PRIMARY KEY);");

    db.execute_sql("BEGIN;");
    db.execute_sql("INSERT INTO users VALUES ('Alice');");
    db.execute_sql("INSERT INTO users VALUES ('Bob');");

    {
        auto res = db.execute_sql("SELECT COUNT(*) FROM users;");
        assert(expect_selected(res).rows[0][0] == Value::integer(2));
    }

    db.execute_sql("ROLLBACK;");

    {
        auto res = db.execute_sql("SELECT COUNT(*) FROM users;");
        assert(expect_selected(res).rows[0][0] == Value::integer(0));
    }

    db.execute_sql("BEGIN;");
    db.execute_sql("INSERT INTO users VALUES ('Alice');");
    db.execute_sql("INSERT INTO users VALUES ('Bob');");
    db.execute_sql("COMMIT;");

    {
        auto res = db.execute_sql("SELECT COUNT(*) FROM users;");
        assert(expect_selected(res).rows[0][0] == Value::integer(2));
    }

    std::filesystem::remove(path);
}

void test_alter_and_drop_table() {
    auto path = temp_db_path("test_ddl.db");
    std::filesystem::remove(path);

    auto db = Database::open(path);

    db.execute_sql("CREATE TABLE old_table (id INTEGER PRIMARY KEY);");
    db.execute_sql("INSERT INTO old_table VALUES (100);");

    db.execute_sql("ALTER TABLE old_table RENAME TO new_table;");
    bool old_err = false;
    try {
        (void)db.execute_sql("SELECT * FROM old_table;");
    } catch (const DbError&) {
        old_err = true;
    }
    assert(old_err);

    db.execute_sql("ALTER TABLE new_table ADD COLUMN description TEXT;");
    {
        auto res = db.execute_sql("SELECT * FROM new_table;");
        const auto& sel = expect_selected(res);
        assert((sel.columns == std::vector<std::string>{"id", "description"}));
        assert(sel.rows[0][0] == Value::integer(100));
        assert(sel.rows[0][1] == Value::null());
    }

    db.execute_sql("ALTER TABLE new_table RENAME COLUMN description TO desc;");
    {
        auto res = db.execute_sql("SELECT * FROM new_table;");
        const auto& sel = expect_selected(res);
        assert((sel.columns == std::vector<std::string>{"id", "desc"}));
    }

    db.execute_sql("DROP TABLE new_table;");
    bool dropped_err = false;
    try {
        (void)db.execute_sql("SELECT * FROM new_table;");
    } catch (const DbError&) {
        dropped_err = true;
    }
    assert(dropped_err);

    std::filesystem::remove(path);
}

void test_csv_import_export_utilities() {
    auto path = temp_db_path("test_csv.db");
    auto csv_path = temp_db_path("test_export.csv");
    std::filesystem::remove(path);
    std::filesystem::remove(csv_path);

    auto db = Database::open(path);

    db.execute_sql("CREATE TABLE clients (id INTEGER PRIMARY KEY, name TEXT, email TEXT);");
    db.execute_sql(
        "INSERT INTO clients VALUES (1, 'Alice', 'alice@mail.com'), (2, 'Bob', 'bob@mail.com');"
    );

    const size_t exported = db.export_csv("clients", csv_path);
    assert(exported == 2);

    std::ifstream ifs(csv_path);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    const std::string content = oss.str();
    assert(content.find("id,name,email") != std::string::npos);
    assert(content.find("1,\"Alice\",\"alice@mail.com\"") != std::string::npos);

    db.execute_sql("DELETE FROM clients;");
    assert(db.row_count("clients") == 0);

    const size_t imported = db.import_csv("clients", csv_path);
    assert(imported == 2);
    assert(db.row_count("clients") == 2);

    std::filesystem::remove(path);
    std::filesystem::remove(csv_path);
}

}  // namespace

int main() {
    struct TestCase {
        const char* name;
        void (*fn)();
    };

    const TestCase cases[] = {
        {"test_autoincrement_and_filtering", test_autoincrement_and_filtering},
        {"test_aggregates_group_by_having", test_aggregates_group_by_having},
        {"test_distinct_orderby_limit", test_distinct_orderby_limit},
        {"test_rollback_journal_transactions", test_rollback_journal_transactions},
        {"test_alter_and_drop_table", test_alter_and_drop_table},
        {"test_csv_import_export_utilities", test_csv_import_export_utilities},
    };

    int passed = 0;
    for (const auto& tc : cases) {
        tc.fn();
        std::cout << "  [PASS] " << tc.name << "\n";
        ++passed;
    }
    std::cout << "Advanced tests passed: " << passed << "/" << (sizeof(cases) / sizeof(cases[0])) << "\n";
    return 0;
}
