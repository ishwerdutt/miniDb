#include <cassert>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "minidb/catalog/schema.hpp"
#include "minidb/error.hpp"
#include "minidb/sql/ast.hpp"
#include "minidb/sql/parser.hpp"
#include "minidb/sql/tokenizer.hpp"
#include "minidb/storage/btree.hpp"
#include "minidb/storage/page.hpp"
#include "minidb/storage/pager.hpp"
#include "minidb/types.hpp"

using namespace minidb;
using namespace minidb::storage;
using namespace minidb::catalog;
using namespace minidb::sql;

namespace {

std::filesystem::path temp_db_path(const std::string& name) {
    auto dir = std::filesystem::temp_directory_path() / "minidb_cpp_unit_tests";
    std::filesystem::create_directories(dir);
    return dir / name;
}

std::vector<uint8_t> to_bytes(const std::string& s) {
    return std::vector<uint8_t>(s.begin(), s.end());
}

std::string format_padded(const std::string& prefix, uint32_t i) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%s_%04u", prefix.c_str(), i);
    return std::string(buf);
}

Statement parse_sql(const std::string& sql) {
    auto tokens = Tokenizer(sql).tokenize();
    return Parser(std::move(tokens)).parse();
}

// ── types tests ──────────────────────────────────────────────────────────────

void value_roundtrip_integer() {
    Value v = Value::integer(42);
    auto bytes = v.serialize();
    auto [decoded, consumed] = Value::deserialize(bytes, 0);
    assert(consumed == bytes.size());
    assert(v == decoded);
}

void value_roundtrip_text() {
    Value v = Value::text("hello world");
    auto bytes = v.serialize();
    auto [decoded, consumed] = Value::deserialize(bytes, 0);
    assert(consumed == bytes.size());
    assert(v == decoded);
}

void value_roundtrip_null() {
    Value v = Value::null();
    auto bytes = v.serialize();
    auto [decoded, consumed] = Value::deserialize(bytes, 0);
    assert(consumed == bytes.size());
    assert(v == decoded);
}

void value_roundtrip_real() {
    Value v = Value::real(3.14);
    auto bytes = v.serialize();
    auto [decoded, consumed] = Value::deserialize(bytes, 0);
    assert(consumed == bytes.size());
    assert(decoded.is_real());
    assert(std::abs(decoded.as_real() - 3.14) < 1e-12);
}

void value_roundtrip_boolean() {
    Value v = Value::boolean(true);
    auto bytes = v.serialize();
    auto [decoded, consumed] = Value::deserialize(bytes, 0);
    assert(consumed == bytes.size());
    assert(v == decoded);
}

void row_roundtrip() {
    Row row({
        Value::integer(1),
        Value::text("Alice"),
        Value::boolean(false),
        Value::null(),
        Value::real(9.81),
    });
    auto bytes = row.serialize();
    Row decoded = Row::deserialize(bytes);
    assert(row == decoded);
}

void data_type_from_string() {
    assert(data_type_from_str("INTEGER") == DataType::Integer);
    assert(data_type_from_str("text") == DataType::Text);
    assert(data_type_from_str("BOOL") == DataType::Boolean);
    bool threw = false;
    try {
        (void)data_type_from_str("BLOB");
    } catch (const DbError&) {
        threw = true;
    }
    assert(threw);
}

// ── page tests ───────────────────────────────────────────────────────────────

void leaf_insert_and_read() {
    Page page = Page::new_leaf();
    auto key = to_bytes("key1");
    auto val = to_bytes("value1");
    assert(page.insert_leaf_cell(0, key, val));
    assert(page.num_cells() == 1);
    auto [rk, rv] = page.read_leaf_cell(page.cell_offset(0));
    assert(std::equal(rk.begin(), rk.end(), key.begin(), key.end()));
    assert(std::equal(rv.begin(), rv.end(), val.begin(), val.end()));
}

void leaf_multiple_inserts_sorted() {
    Page page = Page::new_leaf();
    assert(page.insert_leaf_cell(0, to_bytes("c"), to_bytes("3")));
    assert(page.insert_leaf_cell(0, to_bytes("a"), to_bytes("1")));
    assert(page.insert_leaf_cell(1, to_bytes("b"), to_bytes("2")));
    assert(page.num_cells() == 3);

    auto [k0, _0] = page.read_leaf_cell(page.cell_offset(0));
    auto [k1, _1] = page.read_leaf_cell(page.cell_offset(1));
    auto [k2, _2] = page.read_leaf_cell(page.cell_offset(2));
    assert(std::string(k0.begin(), k0.end()) == "a");
    assert(std::string(k1.begin(), k1.end()) == "b");
    assert(std::string(k2.begin(), k2.end()) == "c");
}

void leaf_delete() {
    Page page = Page::new_leaf();
    assert(page.insert_leaf_cell(0, to_bytes("a"), to_bytes("1")));
    assert(page.insert_leaf_cell(1, to_bytes("b"), to_bytes("2")));
    page.delete_cell(0);
    assert(page.num_cells() == 1);
    auto [k, _] = page.read_leaf_cell(page.cell_offset(0));
    assert(std::string(k.begin(), k.end()) == "b");
}

void internal_insert_and_read() {
    Page page = Page::new_internal();
    auto key = to_bytes("split_key");
    assert(page.insert_internal_cell(0, 42, key));
    assert(page.num_cells() == 1);
    auto [child, rk] = page.read_internal_cell(page.cell_offset(0));
    assert(child == 42);
    assert(std::string(rk.begin(), rk.end()) == "split_key");
}

// ── pager tests ──────────────────────────────────────────────────────────────

void create_and_reopen() {
    auto path = temp_db_path("test_create.db");
    std::filesystem::remove(path);

    {
        Pager pager = Pager::open(path);
        uint32_t pg = pager.allocate_page();
        Page& page = pager.get_page_mut(pg);
        assert(page.insert_leaf_cell(0, to_bytes("hello"), to_bytes("world")));
        pager.flush();
    }

    {
        Pager pager = Pager::open(path);
        assert(pager.total_pages >= 2);
        const Page& page = pager.get_page(1);
        auto [k, v] = page.read_leaf_cell(page.cell_offset(0));
        assert(std::string(k.begin(), k.end()) == "hello");
        assert(std::string(v.begin(), v.end()) == "world");
    }

    std::filesystem::remove(path);
}

// ── btree tests ──────────────────────────────────────────────────────────────

void insert_and_find() {
    auto path = temp_db_path("btree_basic.db");
    std::filesystem::remove(path);

    Pager pager = Pager::open(path);
    uint32_t root = pager.allocate_page();
    pager.get_page_mut(root) = Page::new_leaf();

    BTree tree(pager, root);
    tree.insert(to_bytes("key1"), to_bytes("val1"));
    tree.insert(to_bytes("key3"), to_bytes("val3"));
    tree.insert(to_bytes("key2"), to_bytes("val2"));

    assert(tree.find(to_bytes("key1")) == to_bytes("val1"));
    assert(tree.find(to_bytes("key2")) == to_bytes("val2"));
    assert(tree.find(to_bytes("key3")) == to_bytes("val3"));
    assert(!tree.find(to_bytes("key4")).has_value());

    std::filesystem::remove(path);
}

void scan_sorted() {
    auto path = temp_db_path("btree_scan.db");
    std::filesystem::remove(path);

    Pager pager = Pager::open(path);
    uint32_t root = pager.allocate_page();
    pager.get_page_mut(root) = Page::new_leaf();

    BTree tree(pager, root);
    tree.insert(to_bytes("c"), to_bytes("3"));
    tree.insert(to_bytes("a"), to_bytes("1"));
    tree.insert(to_bytes("b"), to_bytes("2"));

    auto entries = tree.scan();
    assert(entries.size() == 3);
    assert(entries[0].first == to_bytes("a"));
    assert(entries[1].first == to_bytes("b"));
    assert(entries[2].first == to_bytes("c"));

    std::filesystem::remove(path);
}

void delete_key() {
    auto path = temp_db_path("btree_del.db");
    std::filesystem::remove(path);

    Pager pager = Pager::open(path);
    uint32_t root = pager.allocate_page();
    pager.get_page_mut(root) = Page::new_leaf();

    BTree tree(pager, root);
    tree.insert(to_bytes("a"), to_bytes("1"));
    tree.insert(to_bytes("b"), to_bytes("2"));

    assert(tree.remove(to_bytes("a")));
    assert(!tree.find(to_bytes("a")).has_value());
    assert(tree.find(to_bytes("b")) == to_bytes("2"));
    assert(!tree.remove(to_bytes("z")));

    std::filesystem::remove(path);
}

void insert_many_triggers_split() {
    auto path = temp_db_path("btree_split.db");
    std::filesystem::remove(path);

    Pager pager = Pager::open(path);
    uint32_t root = pager.allocate_page();
    pager.get_page_mut(root) = Page::new_leaf();

    BTree tree(pager, root);
    for (uint32_t i = 0; i < 100; ++i) {
        tree.insert(to_bytes(format_padded("key", i)), to_bytes(format_padded("val", i)));
    }
    for (uint32_t i = 0; i < 100; ++i) {
        auto found = tree.find(to_bytes(format_padded("key", i)));
        assert(found == to_bytes(format_padded("val", i)));
    }
    auto entries = tree.scan();
    assert(entries.size() == 100);
    for (size_t i = 0; i + 1 < entries.size(); ++i) {
        assert(entries[i].first < entries[i + 1].first);
    }

    std::filesystem::remove(path);
}

void insert_500_multi_level_internal_splits() {
    auto path = temp_db_path("btree_deep_split.db");
    std::filesystem::remove(path);

    Pager pager = Pager::open(path);
    uint32_t root = pager.allocate_page();
    pager.get_page_mut(root) = Page::new_leaf();

    BTree tree(pager, root);
    const std::string padding(120, 'x');
    for (uint32_t i = 0; i < 500; ++i) {
        tree.insert(to_bytes(format_padded("item", i)),
                    to_bytes(format_padded("payload", i) + padding));
    }
    pager.flush();

    for (uint32_t i = 0; i < 500; ++i) {
        auto found = tree.find(to_bytes(format_padded("item", i)));
        assert(found.has_value());
        assert(*found == to_bytes(format_padded("payload", i) + padding));
    }
    auto entries = tree.scan();
    assert(entries.size() == 500);
    for (size_t i = 0; i + 1 < entries.size(); ++i) {
        assert(entries[i].first < entries[i + 1].first);
    }

    std::filesystem::remove(path);
}

// ── catalog tests ────────────────────────────────────────────────────────────

void schema_roundtrip_with_autoincrement() {
    TableSchema schema{
        "users",
        {
            Column{"id", DataType::Integer, true, false, true},
            Column{"name", DataType::Text, false, false, false},
        },
        42,
        100,
    };
    auto bytes = schema.serialize();
    TableSchema decoded = TableSchema::deserialize(bytes);
    assert(decoded.name == "users");
    assert(decoded.root_page == 42);
    assert(decoded.auto_increment_next == 100);
    assert(decoded.columns[0].is_autoincrement);
    assert(!decoded.columns[1].is_autoincrement);
}

void catalog_create_drop_list() {
    auto path = temp_db_path("catalog_adv_test.db");
    std::filesystem::remove(path);

    Pager pager = Pager::open(path);
    Catalog::initialize(pager);

    uint32_t root = pager.allocate_page();
    pager.get_page_mut(root) = Page::new_leaf();

    TableSchema schema{"users", {Column{"id", DataType::Integer, true, false, false}}, root, 0};
    Catalog::create_table(pager, schema);

    assert(Catalog::get_table(pager, "users").has_value());
    assert(Catalog::list_tables(pager) == std::vector<std::string>{"users"});

    assert(Catalog::drop_table(pager, "users"));
    assert(!Catalog::get_table(pager, "users").has_value());
    assert(Catalog::list_tables(pager).empty());

    std::filesystem::remove(path);
}

// ── tokenizer tests ──────────────────────────────────────────────────────────

bool has_token(const std::vector<Token>& tokens, TokenType t) {
    for (const auto& tok : tokens) {
        if (tok.type == t) return true;
    }
    return false;
}

void simple_select() {
    auto tokens = Tokenizer("SELECT * FROM users;").tokenize();
    std::vector<Token> expected{
        Token::simple(TokenType::Select),
        Token::simple(TokenType::Asterisk),
        Token::simple(TokenType::From),
        Token::ident("users"),
        Token::simple(TokenType::Semicolon),
        Token::simple(TokenType::Eof),
    };
    assert(tokens == expected);
}

void order_by_limit() {
    auto tokens = Tokenizer("ORDER BY name DESC LIMIT 10 OFFSET 5").tokenize();
    assert(has_token(tokens, TokenType::Order));
    assert(has_token(tokens, TokenType::By));
    assert(has_token(tokens, TokenType::Desc));
    assert(has_token(tokens, TokenType::Limit));
    assert(has_token(tokens, TokenType::Offset));
}

void aggregates() {
    auto tokens = Tokenizer("SELECT COUNT(*) AS total FROM t GROUP BY x HAVING COUNT(*) > 1").tokenize();
    assert(has_token(tokens, TokenType::Count));
    assert(has_token(tokens, TokenType::As));
    assert(has_token(tokens, TokenType::Group));
    assert(has_token(tokens, TokenType::Having));
}

void like_is_in_between() {
    auto tokens = Tokenizer(
        "WHERE name LIKE '%test%' AND age BETWEEN 18 AND 65 AND id IN (1,2) AND email IS NOT NULL"
    ).tokenize();
    assert(has_token(tokens, TokenType::Like));
    assert(has_token(tokens, TokenType::Between));
    assert(has_token(tokens, TokenType::In));
    assert(has_token(tokens, TokenType::Is));
}

void ddl_keywords() {
    auto tokens = Tokenizer("DROP TABLE IF EXISTS t; ALTER TABLE t ADD COLUMN x INTEGER;").tokenize();
    assert(has_token(tokens, TokenType::Drop));
    assert(has_token(tokens, TokenType::If));
    assert(has_token(tokens, TokenType::Exists));
    assert(has_token(tokens, TokenType::Alter));
    assert(has_token(tokens, TokenType::Add));
    assert(has_token(tokens, TokenType::Column));
}

void transaction_keywords() {
    auto tokens = Tokenizer("BEGIN TRANSACTION; COMMIT; ROLLBACK;").tokenize();
    assert(has_token(tokens, TokenType::Begin));
    assert(has_token(tokens, TokenType::Transaction));
    assert(has_token(tokens, TokenType::Commit));
    assert(has_token(tokens, TokenType::Rollback));
}

void escaped_string() {
    auto tokens = Tokenizer("'it''s'").tokenize();
    std::vector<Token> expected{Token::str("it's"), Token::simple(TokenType::Eof)};
    assert(tokens == expected);
}

// ── parser tests ─────────────────────────────────────────────────────────────

void parse_create_table() {
    auto stmt = parse_sql("CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT NOT NULL, email TEXT);");
    const auto* ct = std::get_if<CreateTableStatement>(&stmt);
    assert(ct != nullptr);
    assert(ct->table_name == "users");
    assert(ct->columns.size() == 3);
    assert(ct->columns[0].is_primary_key);
}

void parse_create_if_not_exists() {
    auto stmt = parse_sql("CREATE TABLE IF NOT EXISTS t (id INTEGER PRIMARY KEY);");
    const auto* ct = std::get_if<CreateTableStatement>(&stmt);
    assert(ct != nullptr);
    assert(ct->if_not_exists);
}

void parse_drop_table() {
    auto stmt = parse_sql("DROP TABLE IF EXISTS users;");
    const auto* dt = std::get_if<DropTableStatement>(&stmt);
    assert(dt != nullptr);
    assert(dt->table_name == "users");
    assert(dt->if_exists);
}

void parse_alter_add_column() {
    auto stmt = parse_sql("ALTER TABLE users ADD COLUMN age INTEGER;");
    const auto* at = std::get_if<AlterTableStatement>(&stmt);
    assert(at != nullptr);
    assert(at->table_name == "users");
    const auto* add = std::get_if<AlterAddColumn>(&at->action);
    assert(add != nullptr);
    assert(add->column.name == "age");
}

void parse_multi_row_insert() {
    auto stmt = parse_sql("INSERT INTO t (a, b) VALUES (1, 'x'), (2, 'y'), (3, 'z');");
    const auto* ins = std::get_if<InsertStatement>(&stmt);
    assert(ins != nullptr);
    assert(ins->value_rows.size() == 3);
    assert((ins->columns == std::vector<std::string>{"a", "b"}));
}

void parse_select_distinct_order_limit() {
    auto stmt = parse_sql("SELECT DISTINCT name FROM users ORDER BY name ASC LIMIT 10 OFFSET 5;");
    const auto* sel = std::get_if<SelectStatement>(&stmt);
    assert(sel != nullptr);
    assert(sel->distinct);
    assert(sel->order_by.size() == 1);
    assert(!sel->order_by[0].descending);
    assert(sel->limit != nullptr);
    assert(sel->offset != nullptr);
}

void parse_select_aggregate() {
    auto stmt = parse_sql("SELECT COUNT(*), AVG(score) AS avg_score FROM t GROUP BY city HAVING COUNT(*) > 3;");
    const auto* sel = std::get_if<SelectStatement>(&stmt);
    assert(sel != nullptr);
    assert(sel->columns.size() == 2);
    assert((sel->group_by == std::vector<std::string>{"city"}));
    assert(sel->having != nullptr);
}

void parse_like() {
    auto stmt = parse_sql("SELECT * FROM t WHERE name LIKE '%alice%';");
    const auto* sel = std::get_if<SelectStatement>(&stmt);
    assert(sel != nullptr && sel->where_clause != nullptr);
    const auto* lk = std::get_if<ExprLike>(&sel->where_clause->node);
    assert(lk != nullptr);
    assert(lk->pattern == "%alice%");
    assert(!lk->negated);
}

void parse_is_null() {
    auto stmt = parse_sql("SELECT * FROM t WHERE email IS NOT NULL;");
    const auto* sel = std::get_if<SelectStatement>(&stmt);
    assert(sel != nullptr && sel->where_clause != nullptr);
    const auto* isn = std::get_if<ExprIsNull>(&sel->where_clause->node);
    assert(isn != nullptr);
    assert(isn->negated);
}

void parse_in_list() {
    auto stmt = parse_sql("SELECT * FROM t WHERE id IN (1, 2, 3);");
    const auto* sel = std::get_if<SelectStatement>(&stmt);
    assert(sel != nullptr && sel->where_clause != nullptr);
    const auto* inl = std::get_if<ExprInList>(&sel->where_clause->node);
    assert(inl != nullptr);
    assert(inl->list.size() == 3);
    assert(!inl->negated);
}

void parse_between() {
    auto stmt = parse_sql("SELECT * FROM t WHERE age BETWEEN 18 AND 65;");
    const auto* sel = std::get_if<SelectStatement>(&stmt);
    assert(sel != nullptr && sel->where_clause != nullptr);
    const auto* btw = std::get_if<ExprBetween>(&sel->where_clause->node);
    assert(btw != nullptr);
    assert(!btw->negated);
}

void parse_transaction() {
    assert(std::holds_alternative<BeginStatement>(parse_sql("BEGIN TRANSACTION;")));
    assert(std::holds_alternative<CommitStatement>(parse_sql("COMMIT;")));
    assert(std::holds_alternative<RollbackStatement>(parse_sql("ROLLBACK;")));
}

void parse_autoincrement() {
    auto stmt = parse_sql("CREATE TABLE t (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT);");
    const auto* ct = std::get_if<CreateTableStatement>(&stmt);
    assert(ct != nullptr);
    assert(ct->columns[0].is_autoincrement);
}

void parse_select_with_where() {
    auto stmt = parse_sql("SELECT name FROM users WHERE id = 1;");
    const auto* sel = std::get_if<SelectStatement>(&stmt);
    assert(sel != nullptr);
    assert(sel->where_clause != nullptr);
    assert(sel->columns.size() == 1);
}

void parse_update() {
    auto stmt = parse_sql("UPDATE users SET name = 'Bob' WHERE id = 1;");
    const auto* upd = std::get_if<UpdateStatement>(&stmt);
    assert(upd != nullptr);
    assert(upd->assignments.size() == 1);
    assert(upd->where_clause != nullptr);
}

void parse_delete() {
    auto stmt = parse_sql("DELETE FROM users WHERE id = 2;");
    const auto* del = std::get_if<DeleteStatement>(&stmt);
    assert(del != nullptr);
    assert(del->where_clause != nullptr);
}

}  // namespace

int main() {
    struct TestCase {
        const char* name;
        void (*fn)();
    };

    const TestCase cases[] = {
        {"value_roundtrip_integer", value_roundtrip_integer},
        {"value_roundtrip_text", value_roundtrip_text},
        {"value_roundtrip_null", value_roundtrip_null},
        {"value_roundtrip_real", value_roundtrip_real},
        {"value_roundtrip_boolean", value_roundtrip_boolean},
        {"row_roundtrip", row_roundtrip},
        {"data_type_from_string", data_type_from_string},
        {"leaf_insert_and_read", leaf_insert_and_read},
        {"leaf_multiple_inserts_sorted", leaf_multiple_inserts_sorted},
        {"leaf_delete", leaf_delete},
        {"internal_insert_and_read", internal_insert_and_read},
        {"create_and_reopen", create_and_reopen},
        {"insert_and_find", insert_and_find},
        {"scan_sorted", scan_sorted},
        {"delete_key", delete_key},
        {"insert_many_triggers_split", insert_many_triggers_split},
        {"insert_500_multi_level_internal_splits", insert_500_multi_level_internal_splits},
        {"schema_roundtrip_with_autoincrement", schema_roundtrip_with_autoincrement},
        {"catalog_create_drop_list", catalog_create_drop_list},
        {"simple_select", simple_select},
        {"order_by_limit", order_by_limit},
        {"aggregates", aggregates},
        {"like_is_in_between", like_is_in_between},
        {"ddl_keywords", ddl_keywords},
        {"transaction_keywords", transaction_keywords},
        {"escaped_string", escaped_string},
        {"parse_create_table", parse_create_table},
        {"parse_create_if_not_exists", parse_create_if_not_exists},
        {"parse_drop_table", parse_drop_table},
        {"parse_alter_add_column", parse_alter_add_column},
        {"parse_multi_row_insert", parse_multi_row_insert},
        {"parse_select_distinct_order_limit", parse_select_distinct_order_limit},
        {"parse_select_aggregate", parse_select_aggregate},
        {"parse_like", parse_like},
        {"parse_is_null", parse_is_null},
        {"parse_in_list", parse_in_list},
        {"parse_between", parse_between},
        {"parse_transaction", parse_transaction},
        {"parse_autoincrement", parse_autoincrement},
        {"parse_select_with_where", parse_select_with_where},
        {"parse_update", parse_update},
        {"parse_delete", parse_delete},
    };

    int passed = 0;
    for (const auto& tc : cases) {
        tc.fn();
        std::cout << "  [PASS] " << tc.name << "\n";
        ++passed;
    }
    std::cout << "Unit tests passed: " << passed << "/" << (sizeof(cases) / sizeof(cases[0])) << "\n";
    return 0;
}
