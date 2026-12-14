# MiniDB (C++20)

MiniDB is a SQLite-inspired relational database engine written from scratch in C++20 with zero external dependencies. It includes a hand-written SQL tokenizer and recursive-descent parser, query executor, fixed-size 4 KiB slotted-page storage engine, page-caching pager with rollback journal, and B-Tree table/catalog persistence in a single `.db` file.

## Features

- **Storage Engine:** 4 KiB (`4096`-byte) slotted pages, disk-backed B-Tree with leaf/internal node splitting and sorted scan, in-memory page cache, and `BEGIN` / `COMMIT` / `ROLLBACK` rollback-journal transactions.
- **SQL Engine:** `CREATE TABLE` (`IF NOT EXISTS`), `DROP TABLE` (`IF EXISTS`), `ALTER TABLE` (`ADD COLUMN`, `RENAME TO`, `RENAME COLUMN`), multi-row `INSERT`, `SELECT`, `UPDATE`, and `DELETE`.
- **Query Processing:** `WHERE` filtering (`LIKE`, `IN`, `BETWEEN`, `IS NULL`), `GROUP BY`, `HAVING`, aggregates (`COUNT`, `SUM`, `AVG`, `MIN`, `MAX`), `DISTINCT`, `ORDER BY`, `LIMIT`, and `OFFSET`.
- **Interactive REPL & Utilities:** `.open`, `.tables`, `.schema`, `.dump`, `.count`, `.import <csv> <table>`, and `.export <table> <csv>`.

## Build & Test

```bash
cmake -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Run the interactive REPL:

```bash
./build/minidb my_data.db
```
