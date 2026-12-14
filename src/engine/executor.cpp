#include "minidb/engine/executor.hpp"

#include <algorithm>
#include <cctype>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#include "minidb/error.hpp"
#include "minidb/storage/btree.hpp"
#include "minidb/storage/page.hpp"

namespace minidb::engine {

namespace {

struct SortableRow {
    std::vector<Value> projected;
    Row original;
};

std::string bytes_key(const std::vector<uint8_t>& bytes) {
    return std::string(bytes.begin(), bytes.end());
}

std::string to_upper_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

std::string agg_func_name(sql::AggFunc f) {
    switch (f) {
        case sql::AggFunc::Count: return "COUNT";
        case sql::AggFunc::Sum: return "SUM";
        case sql::AggFunc::Avg: return "AVG";
        case sql::AggFunc::Min: return "MIN";
        case sql::AggFunc::Max: return "MAX";
    }
    return "AGG";
}

bool compare_values_lt(const Value& lv, const Value& rv) {
    if (lv.is_integer() && rv.is_integer()) return lv.as_integer() < rv.as_integer();
    if (lv.is_real() && rv.is_real()) return lv.as_real() < rv.as_real();
    if (lv.is_integer() && rv.is_real()) return static_cast<double>(lv.as_integer()) < rv.as_real();
    if (lv.is_real() && rv.is_integer()) return lv.as_real() < static_cast<double>(rv.as_integer());
    if (lv.is_text() && rv.is_text()) return lv.as_text() < rv.as_text();
    if (lv.is_boolean() && rv.is_boolean()) return lv.as_boolean() < rv.as_boolean();
    throw DbError::execution("Cannot compare " + lv.to_string() + " and " + rv.to_string());
}

bool compare_values_eq(const Value& lv, const Value& rv) {
    if (lv.is_integer() && rv.is_real()) return static_cast<double>(lv.as_integer()) == rv.as_real();
    if (lv.is_real() && rv.is_integer()) return lv.as_real() == static_cast<double>(rv.as_integer());
    return lv == rv;
}

bool like_match(const std::string& text, const std::string& pattern) {
    const size_t n = text.size();
    const size_t m = pattern.size();
    std::vector<uint8_t> dp(m + 1, 0);
    std::vector<uint8_t> next(m + 1, 0);

    dp[0] = 1;
    for (size_t j = 1; j <= m; ++j) {
        if (pattern[j - 1] == '%') dp[j] = dp[j - 1];
    }

    for (size_t i = 1; i <= n; ++i) {
        std::fill(next.begin(), next.end(), 0);
        const char tc = static_cast<char>(std::tolower(static_cast<unsigned char>(text[i - 1])));
        for (size_t j = 1; j <= m; ++j) {
            const char pc = static_cast<char>(std::tolower(static_cast<unsigned char>(pattern[j - 1])));
            if (pc == '%') {
                next[j] = next[j - 1] || dp[j];
            } else if (pc == '_' || pc == tc) {
                next[j] = dp[j - 1];
            }
        }
        dp.swap(next);
    }
    return dp[m] != 0;
}

Value eval_aggregate(sql::AggFunc func,
                     const sql::AggArg& arg,
                     const std::vector<Row>& group_rows,
                     const catalog::TableSchema& schema) {
    if (func == sql::AggFunc::Count) {
        if (arg.is_wildcard) {
            return Value::integer(static_cast<int64_t>(group_rows.size()));
        }
        auto col_idx = schema.column_index(arg.column);
        if (!col_idx.has_value()) throw DbError::column_not_found(arg.column);
        int64_t count = 0;
        for (const auto& r : group_rows) {
            const Value& v = (*col_idx < r.values.size()) ? r.values[*col_idx] : Value::null();
            if (!v.is_null()) ++count;
        }
        return Value::integer(count);
    }

    if (arg.is_wildcard) {
        throw DbError::execution("SUM/AVG/MIN/MAX require a column argument");
    }
    auto col_idx = schema.column_index(arg.column);
    if (!col_idx.has_value()) throw DbError::column_not_found(arg.column);

    if (func == sql::AggFunc::Sum || func == sql::AggFunc::Avg) {
        int64_t sum_int = 0;
        double sum_real = 0.0;
        bool is_real = false;
        size_t count = 0;

        for (const auto& r : group_rows) {
            if (*col_idx >= r.values.size()) continue;
            const Value& val = r.values[*col_idx];
            if (val.is_null()) continue;
            if (val.is_integer()) {
                sum_int += val.as_integer();
                sum_real += static_cast<double>(val.as_integer());
                ++count;
            } else if (val.is_real()) {
                sum_real += val.as_real();
                is_real = true;
                ++count;
            } else {
                throw DbError::execution("Cannot sum/avg non-numeric value: " + val.to_string());
            }
        }

        if (count == 0) return Value::null();
        if (func == sql::AggFunc::Sum) {
            return is_real ? Value::real(sum_real) : Value::integer(sum_int);
        }
        return Value::real(sum_real / static_cast<double>(count));
    }

    std::optional<Value> best;
    for (const auto& r : group_rows) {
        if (*col_idx >= r.values.size()) continue;
        const Value& val = r.values[*col_idx];
        if (val.is_null()) continue;
        if (!best.has_value()) {
            best = val;
        } else {
            const bool is_less = compare_values_lt(val, *best);
            if (func == sql::AggFunc::Min) {
                if (is_less) best = val;
            } else {
                if (!is_less && !compare_values_eq(val, *best)) best = val;
            }
        }
    }
    return best.value_or(Value::null());
}

bool compare_sort_keys_lt(const SortableRow& a,
                          const SortableRow& b,
                          const std::vector<sql::OrderByItem>& order_by,
                          const catalog::TableSchema& schema,
                          const std::vector<sql::SelectItem>& sel_cols) {
    for (const auto& item : order_by) {
        std::optional<Value> val_a;
        std::optional<Value> val_b;

        for (size_t i = 0; i < sel_cols.size(); ++i) {
            bool matches = false;
            if (const auto* col = std::get_if<sql::SelectColumn>(&sel_cols[i])) {
                matches = (col->name == item.column) ||
                          (col->alias.has_value() && *col->alias == item.column);
            } else if (const auto* agg = std::get_if<sql::SelectAggregate>(&sel_cols[i])) {
                matches = agg->alias.has_value() && *agg->alias == item.column;
            }
            if (matches) {
                val_a = a.projected[i];
                val_b = b.projected[i];
                break;
            }
        }

        if (!val_a.has_value()) {
            auto idx = schema.column_index(item.column);
            if (idx.has_value()) {
                val_a = (*idx < a.original.values.size()) ? a.original.values[*idx] : Value::null();
                val_b = (*idx < b.original.values.size()) ? b.original.values[*idx] : Value::null();
            } else {
                val_a = Value::null();
                val_b = Value::null();
            }
        }

        if (compare_values_eq(*val_a, *val_b)) continue;

        bool is_less = false;
        try {
            is_less = compare_values_lt(*val_a, *val_b);
        } catch (const DbError&) {
            is_less = false;
        }
        return item.descending ? !is_less : is_less;
    }
    return false;
}

template <typename T>
bool apply_cmp(const T& a, const T& b, sql::BinaryOperator op) {
    switch (op) {
        case sql::BinaryOperator::Eq: return a == b;
        case sql::BinaryOperator::NotEq: return a != b;
        case sql::BinaryOperator::Lt: return a < b;
        case sql::BinaryOperator::Gt: return a > b;
        case sql::BinaryOperator::LtEq: return a <= b;
        case sql::BinaryOperator::GtEq: return a >= b;
        default: return false;
    }
}

}  // namespace

ExecutionResult Executor::execute(const sql::Statement& stmt) {
    return std::visit(
        [this](const auto& s) -> ExecutionResult {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, sql::CreateTableStatement>) {
                return exec_create_table(s);
            } else if constexpr (std::is_same_v<T, sql::InsertStatement>) {
                return exec_insert(s);
            } else if constexpr (std::is_same_v<T, sql::SelectStatement>) {
                return exec_select(s);
            } else if constexpr (std::is_same_v<T, sql::UpdateStatement>) {
                return exec_update(s);
            } else if constexpr (std::is_same_v<T, sql::DeleteStatement>) {
                return exec_delete(s);
            } else if constexpr (std::is_same_v<T, sql::DropTableStatement>) {
                return exec_drop_table(s);
            } else if constexpr (std::is_same_v<T, sql::AlterTableStatement>) {
                return exec_alter_table(s);
            } else if constexpr (std::is_same_v<T, sql::BeginStatement>) {
                pager_.begin_transaction();
                return ResultExecuted{};
            } else if constexpr (std::is_same_v<T, sql::CommitStatement>) {
                pager_.commit_transaction();
                return ResultExecuted{};
            } else {
                pager_.rollback_transaction();
                return ResultExecuted{};
            }
        },
        stmt);
}

ExecutionResult Executor::exec_create_table(const sql::CreateTableStatement& ct) {
    if (catalog::Catalog::get_table(pager_, ct.table_name).has_value()) {
        if (ct.if_not_exists) return ResultExecuted{};
        throw DbError::duplicate_table(ct.table_name);
    }

    std::vector<Column> cols;
    cols.reserve(ct.columns.size());
    for (const auto& c : ct.columns) {
        cols.push_back(Column{c.name, c.data_type, c.is_primary_key, c.is_nullable, c.is_autoincrement});
    }

    const uint32_t root_page = pager_.allocate_page();
    pager_.get_page_mut(root_page) = storage::Page::new_leaf();

    catalog::TableSchema schema{ct.table_name, std::move(cols), root_page, 1};
    catalog::Catalog::create_table(pager_, schema);

    if (!pager_.in_transaction) pager_.flush();
    return ResultCreated{ct.table_name};
}

ExecutionResult Executor::exec_drop_table(const sql::DropTableStatement& dt) {
    const bool exists = catalog::Catalog::get_table(pager_, dt.table_name).has_value();
    if (!exists) {
        if (dt.if_exists) return ResultExecuted{};
        throw DbError::table_not_found(dt.table_name);
    }
    catalog::Catalog::drop_table(pager_, dt.table_name);
    if (!pager_.in_transaction) pager_.flush();
    return ResultDropped{dt.table_name};
}

ExecutionResult Executor::exec_alter_table(const sql::AlterTableStatement& at) {
    catalog::TableSchema schema = get_schema(at.table_name);

    if (const auto* add = std::get_if<sql::AlterAddColumn>(&at.action)) {
        if (schema.column_index(add->column.name).has_value()) {
            throw DbError::execution("Column '" + add->column.name +
                                     "' already exists in table '" + at.table_name + "'");
        }
        schema.columns.push_back(Column{
            add->column.name,
            add->column.data_type,
            add->column.is_primary_key,
            add->column.is_nullable,
            add->column.is_autoincrement,
        });
    } else if (const auto* ren_tbl = std::get_if<sql::AlterRenameTable>(&at.action)) {
        if (catalog::Catalog::get_table(pager_, ren_tbl->new_name).has_value()) {
            throw DbError::duplicate_table(ren_tbl->new_name);
        }
        const std::string old_name = schema.name;
        schema.name = ren_tbl->new_name;
        catalog::Catalog::drop_table(pager_, old_name);
        catalog::Catalog::create_table(pager_, schema);
        if (!pager_.in_transaction) pager_.flush();
        return ResultAltered{ren_tbl->new_name};
    } else if (const auto* ren_col = std::get_if<sql::AlterRenameColumn>(&at.action)) {
        auto idx = schema.column_index(ren_col->old_name);
        if (!idx.has_value()) throw DbError::column_not_found(ren_col->old_name);
        if (schema.column_index(ren_col->new_name).has_value()) {
            throw DbError::execution("Column '" + ren_col->new_name + "' already exists");
        }
        schema.columns[*idx].name = ren_col->new_name;
    }

    catalog::Catalog::update_table(pager_, schema);
    if (!pager_.in_transaction) pager_.flush();
    return ResultAltered{at.table_name};
}

ExecutionResult Executor::exec_insert(const sql::InsertStatement& ins) {
    catalog::TableSchema schema = get_schema(ins.table_name);
    size_t inserted_count = 0;
    bool schema_changed = false;

    for (const auto& exprs : ins.value_rows) {
        std::vector<Value> values = resolve_row_values(schema, ins.columns, exprs);

        uint64_t rowid = 0;
        if (auto pk_idx = schema.primary_key_index(); pk_idx.has_value()) {
            if (schema.columns[*pk_idx].is_autoincrement && values[*pk_idx].is_null()) {
                const uint64_t next_val = schema.auto_increment_next == 0 ? 1 : schema.auto_increment_next;
                values[*pk_idx] = Value::integer(static_cast<int64_t>(next_val));
                schema.auto_increment_next = next_val + 1;
                schema_changed = true;
            }
        } else {
            const uint64_t next_val = schema.auto_increment_next == 0 ? 1 : schema.auto_increment_next;
            rowid = next_val;
            schema.auto_increment_next = next_val + 1;
            schema_changed = true;
        }

        for (size_t i = 0; i < schema.columns.size(); ++i) {
            if (!schema.columns[i].is_nullable && values[i].is_null()) {
                throw DbError::execution("Column '" + schema.columns[i].name + "' cannot be NULL");
            }
        }

        std::vector<uint8_t> key = schema.primary_key_index().has_value()
                                       ? make_key(schema, values)
                                       : Value::integer(static_cast<int64_t>(rowid)).serialize();
        Row row(std::move(values));
        std::vector<uint8_t> row_bytes = row.serialize();

        const uint32_t root = schema.root_page;
        storage::BTree tree(pager_, root);
        try {
            tree.insert(std::move(key), std::move(row_bytes));
        } catch (const DbError& e) {
            if (e.kind() == ErrorKind::PrimaryKeyViolation) {
                throw DbError::primary_key_violation(ins.table_name);
            }
            throw;
        }

        if (tree.root_page != root) {
            schema.root_page = tree.root_page;
            schema_changed = true;
        }
        ++inserted_count;
    }

    if (schema_changed) catalog::Catalog::update_table(pager_, schema);
    if (!pager_.in_transaction) pager_.flush();
    return ResultInserted{inserted_count};
}

std::vector<Value> Executor::resolve_row_values(const catalog::TableSchema& schema,
                                                const std::vector<std::string>& columns,
                                                const std::vector<sql::ExprPtr>& exprs) const {
    if (columns.empty()) {
        if (exprs.size() != schema.columns.size()) {
            throw DbError::execution("Expected " + std::to_string(schema.columns.size()) +
                                     " values, got " + std::to_string(exprs.size()));
        }
        std::vector<Value> vals;
        vals.reserve(exprs.size());
        for (const auto& e : exprs) vals.push_back(eval_literal(*e));
        return vals;
    }

    if (columns.size() != exprs.size()) {
        throw DbError::execution("Column count doesn't match value count");
    }
    std::vector<Value> vals(schema.columns.size(), Value::null());
    for (size_t i = 0; i < columns.size(); ++i) {
        auto idx = schema.column_index(columns[i]);
        if (!idx.has_value()) throw DbError::column_not_found(columns[i]);
        vals[*idx] = eval_literal(*exprs[i]);
    }
    return vals;
}

Value Executor::eval_literal(const sql::Expression& expr) const {
    const auto* lit = std::get_if<sql::ExprLiteral>(&expr.node);
    if (!lit) throw DbError::execution("Expected a literal value");
    return std::visit(
        [](const auto& v) -> Value {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, int64_t>) return Value::integer(v);
            else if constexpr (std::is_same_v<T, double>) return Value::real(v);
            else if constexpr (std::is_same_v<T, std::string>) return Value::text(v);
            else if constexpr (std::is_same_v<T, bool>) return Value::boolean(v);
            else return Value::null();
        },
        lit->value);
}

std::vector<uint8_t> Executor::make_key(const catalog::TableSchema& schema,
                                        const std::vector<Value>& values) const {
    if (auto pk_idx = schema.primary_key_index(); pk_idx.has_value()) {
        const Value& v = (*pk_idx < values.size()) ? values[*pk_idx] : Value::null();
        return v.serialize();
    }
    return Row(values).serialize();
}

ExecutionResult Executor::exec_select(const sql::SelectStatement& sel) {
    const catalog::TableSchema schema = get_schema(sel.table_name);
    storage::BTree tree(pager_, schema.root_page);
    auto entries = tree.scan();

    std::vector<Row> filtered_rows;
    for (const auto& [_, row_bytes] : entries) {
        Row row = Row::deserialize(row_bytes);
        if (sel.where_clause && !eval_where(*sel.where_clause, row, schema)) {
            continue;
        }
        filtered_rows.push_back(std::move(row));
    }

    bool has_aggregates = sel.having != nullptr;
    if (!has_aggregates) {
        for (const auto& item : sel.columns) {
            if (std::holds_alternative<sql::SelectAggregate>(item)) {
                has_aggregates = true;
                break;
            }
        }
    }
    const bool grouping_needed = !sel.group_by.empty() || has_aggregates;

    std::vector<SortableRow> sortable_rows;
    if (grouping_needed) {
        std::vector<std::vector<Row>> group_list;
        std::unordered_map<std::string, size_t> group_index;

        if (sel.group_by.empty()) {
            group_list.push_back(std::move(filtered_rows));
        } else {
            for (auto& row : filtered_rows) {
                std::vector<Value> key_vals;
                key_vals.reserve(sel.group_by.size());
                for (const auto& col_name : sel.group_by) {
                    auto idx = schema.column_index(col_name);
                    if (!idx.has_value()) throw DbError::column_not_found(col_name);
                    key_vals.push_back((*idx < row.values.size()) ? row.values[*idx] : Value::null());
                }
                const std::string key = bytes_key(Row(std::move(key_vals)).serialize());
                auto it = group_index.find(key);
                if (it == group_index.end()) {
                    group_index.emplace(key, group_list.size());
                    group_list.push_back({std::move(row)});
                } else {
                    group_list[it->second].push_back(std::move(row));
                }
            }
        }

        for (const auto& group_rows : group_list) {
            if (sel.having) {
                const Row dummy;
                const Row& ctx_row = group_rows.empty() ? dummy : group_rows[0];
                Value hv = eval_expr(*sel.having, ctx_row, schema, &group_rows);
                if (!hv.is_boolean()) {
                    throw DbError::execution("HAVING clause must evaluate to boolean");
                }
                if (!hv.as_boolean()) continue;
            }

            std::vector<Value> projected;
            for (const auto& item : sel.columns) {
                if (std::holds_alternative<sql::SelectAllColumns>(item)) {
                    if (!group_rows.empty()) {
                        auto vals = group_rows[0].values;
                        while (vals.size() < schema.columns.size()) vals.push_back(Value::null());
                        projected.insert(projected.end(), vals.begin(), vals.end());
                    }
                } else if (const auto* col = std::get_if<sql::SelectColumn>(&item)) {
                    auto idx = schema.column_index(col->name);
                    if (!idx.has_value()) throw DbError::column_not_found(col->name);
                    if (!group_rows.empty() && *idx < group_rows[0].values.size()) {
                        projected.push_back(group_rows[0].values[*idx]);
                    } else {
                        projected.push_back(Value::null());
                    }
                } else if (const auto* agg = std::get_if<sql::SelectAggregate>(&item)) {
                    projected.push_back(eval_aggregate(agg->func, agg->arg, group_rows, schema));
                }
            }

            Row orig = group_rows.empty() ? Row{} : group_rows[0];
            sortable_rows.push_back(SortableRow{std::move(projected), std::move(orig)});
        }
    } else {
        for (auto& row : filtered_rows) {
            std::vector<Value> projected;
            for (const auto& item : sel.columns) {
                if (std::holds_alternative<sql::SelectAllColumns>(item)) {
                    auto vals = row.values;
                    while (vals.size() < schema.columns.size()) vals.push_back(Value::null());
                    projected.insert(projected.end(), vals.begin(), vals.end());
                } else if (const auto* col = std::get_if<sql::SelectColumn>(&item)) {
                    auto idx = schema.column_index(col->name);
                    if (!idx.has_value()) throw DbError::column_not_found(col->name);
                    projected.push_back((*idx < row.values.size()) ? row.values[*idx] : Value::null());
                }
            }
            sortable_rows.push_back(SortableRow{std::move(projected), std::move(row)});
        }
    }

    if (sel.distinct) {
        std::unordered_set<std::string> seen;
        std::vector<SortableRow> unique;
        for (auto& r : sortable_rows) {
            const std::string key = bytes_key(Row(r.projected).serialize());
            if (seen.insert(key).second) unique.push_back(std::move(r));
        }
        sortable_rows = std::move(unique);
    }

    if (!sel.order_by.empty()) {
        std::stable_sort(sortable_rows.begin(), sortable_rows.end(),
                         [&](const SortableRow& a, const SortableRow& b) {
                             return compare_sort_keys_lt(a, b, sel.order_by, schema, sel.columns);
                         });
    }

    std::vector<std::vector<Value>> final_rows;
    final_rows.reserve(sortable_rows.size());
    for (auto& r : sortable_rows) final_rows.push_back(std::move(r.projected));

    const catalog::TableSchema empty_schema;
    const Row empty_row;

    if (sel.offset) {
        Value ov = eval_expr(*sel.offset, empty_row, empty_schema, nullptr);
        if (!ov.is_integer() || ov.as_integer() < 0) {
            throw DbError::execution("OFFSET must be a non-negative integer");
        }
        const size_t offset = static_cast<size_t>(ov.as_integer());
        if (offset < final_rows.size()) {
            final_rows.erase(final_rows.begin(), final_rows.begin() + static_cast<std::ptrdiff_t>(offset));
        } else {
            final_rows.clear();
        }
    }

    if (sel.limit) {
        Value lv = eval_expr(*sel.limit, empty_row, empty_schema, nullptr);
        if (!lv.is_integer() || lv.as_integer() < 0) {
            throw DbError::execution("LIMIT must be a non-negative integer");
        }
        const size_t limit = static_cast<size_t>(lv.as_integer());
        if (limit < final_rows.size()) final_rows.resize(limit);
    }

    std::vector<std::string> col_names;
    for (const auto& item : sel.columns) {
        if (std::holds_alternative<sql::SelectAllColumns>(item)) {
            for (const auto& c : schema.columns) col_names.push_back(c.name);
        } else if (const auto* col = std::get_if<sql::SelectColumn>(&item)) {
            col_names.push_back(col->alias.value_or(col->name));
        } else if (const auto* agg = std::get_if<sql::SelectAggregate>(&item)) {
            const std::string def = agg->arg.is_wildcard
                                        ? agg_func_name(agg->func) + "(*)"
                                        : agg_func_name(agg->func) + "(" + to_upper_ascii(agg->arg.column) + ")";
            col_names.push_back(agg->alias.value_or(def));
        }
    }

    return ResultSelected{std::move(col_names), std::move(final_rows)};
}

ExecutionResult Executor::exec_update(const sql::UpdateStatement& upd) {
    const catalog::TableSchema schema = get_schema(upd.table_name);
    storage::BTree scan_tree(pager_, schema.root_page);
    auto entries = scan_tree.scan();

    std::vector<std::vector<uint8_t>> to_delete;
    std::vector<std::pair<std::vector<uint8_t>, std::vector<uint8_t>>> to_insert;

    for (const auto& [key, row_bytes] : entries) {
        Row row = Row::deserialize(row_bytes);
        const bool matches = !upd.where_clause || eval_where(*upd.where_clause, row, schema);
        if (!matches) continue;

        to_delete.push_back(key);
        for (const auto& assign : upd.assignments) {
            auto idx = schema.column_index(assign.column);
            if (!idx.has_value()) throw DbError::column_not_found(assign.column);
            row.values[*idx] = eval_expr(*assign.value, row, schema, nullptr);
        }
        std::vector<uint8_t> new_key = schema.primary_key_index().has_value()
                                           ? make_key(schema, row.values)
                                           : key;
        to_insert.emplace_back(std::move(new_key), row.serialize());
    }

    const size_t count = to_delete.size();
    uint32_t current_root = schema.root_page;

    for (const auto& key : to_delete) {
        storage::BTree tree(pager_, current_root);
        tree.remove(key);
        current_root = tree.root_page;
    }
    for (auto& [key, val] : to_insert) {
        storage::BTree tree(pager_, current_root);
        tree.insert(std::move(key), std::move(val));
        current_root = tree.root_page;
    }

    if (current_root != schema.root_page) update_table_root(upd.table_name, current_root);
    if (!pager_.in_transaction) pager_.flush();
    return ResultUpdated{count};
}

ExecutionResult Executor::exec_delete(const sql::DeleteStatement& del) {
    const catalog::TableSchema schema = get_schema(del.table_name);
    storage::BTree scan_tree(pager_, schema.root_page);
    auto entries = scan_tree.scan();

    std::vector<std::vector<uint8_t>> to_delete;
    for (const auto& [key, row_bytes] : entries) {
        Row row = Row::deserialize(row_bytes);
        const bool matches = !del.where_clause || eval_where(*del.where_clause, row, schema);
        if (matches) to_delete.push_back(key);
    }

    const size_t count = to_delete.size();
    uint32_t current_root = schema.root_page;
    for (const auto& key : to_delete) {
        storage::BTree tree(pager_, current_root);
        tree.remove(key);
        current_root = tree.root_page;
    }

    if (current_root != schema.root_page) update_table_root(del.table_name, current_root);
    if (!pager_.in_transaction) pager_.flush();
    return ResultDeleted{count};
}

bool Executor::eval_where(const sql::Expression& expr,
                          const Row& row,
                          const catalog::TableSchema& schema) const {
    Value val = eval_expr(expr, row, schema, nullptr);
    if (!val.is_boolean()) throw DbError::execution("WHERE clause must evaluate to a boolean");
    return val.as_boolean();
}

Value Executor::eval_expr(const sql::Expression& expr,
                          const Row& row,
                          const catalog::TableSchema& schema,
                          const std::vector<Row>* group_rows) const {
    if (const auto* lit = std::get_if<sql::ExprLiteral>(&expr.node)) {
        return std::visit(
            [](const auto& v) -> Value {
                using T = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<T, int64_t>) return Value::integer(v);
                else if constexpr (std::is_same_v<T, double>) return Value::real(v);
                else if constexpr (std::is_same_v<T, std::string>) return Value::text(v);
                else if constexpr (std::is_same_v<T, bool>) return Value::boolean(v);
                else return Value::null();
            },
            lit->value);
    }
    if (const auto* col = std::get_if<sql::ExprColumnRef>(&expr.node)) {
        auto idx = schema.column_index(col->name);
        if (!idx.has_value()) throw DbError::column_not_found(col->name);
        return (*idx < row.values.size()) ? row.values[*idx] : Value::null();
    }
    if (const auto* bin = std::get_if<sql::ExprBinaryOp>(&expr.node)) {
        Value lv = eval_expr(*bin->left, row, schema, group_rows);
        Value rv = eval_expr(*bin->right, row, schema, group_rows);
        return eval_binop(lv, bin->op, rv);
    }
    if (const auto* un = std::get_if<sql::ExprUnaryNot>(&expr.node)) {
        Value v = eval_expr(*un->inner, row, schema, group_rows);
        if (!v.is_boolean()) throw DbError::execution("NOT requires a boolean operand");
        return Value::boolean(!v.as_boolean());
    }
    if (const auto* isn = std::get_if<sql::ExprIsNull>(&expr.node)) {
        Value v = eval_expr(*isn->expr, row, schema, group_rows);
        return Value::boolean(v.is_null() ^ isn->negated);
    }
    if (const auto* lk = std::get_if<sql::ExprLike>(&expr.node)) {
        Value v = eval_expr(*lk->expr, row, schema, group_rows);
        if (v.is_null()) return Value::boolean(false);
        if (!v.is_text()) throw DbError::execution("LIKE requires a text operand");
        return Value::boolean(like_match(v.as_text(), lk->pattern) ^ lk->negated);
    }
    if (const auto* inl = std::get_if<sql::ExprInList>(&expr.node)) {
        Value v = eval_expr(*inl->expr, row, schema, group_rows);
        if (v.is_null()) return Value::boolean(false);
        bool found = false;
        for (const auto& item : inl->list) {
            if (compare_values_eq(v, eval_expr(*item, row, schema, group_rows))) {
                found = true;
                break;
            }
        }
        return Value::boolean(found ^ inl->negated);
    }
    if (const auto* btw = std::get_if<sql::ExprBetween>(&expr.node)) {
        Value v = eval_expr(*btw->expr, row, schema, group_rows);
        if (v.is_null()) return Value::boolean(false);
        Value lo = eval_expr(*btw->low, row, schema, group_rows);
        Value hi = eval_expr(*btw->high, row, schema, group_rows);
        const bool ge_low = !compare_values_lt(v, lo);
        const bool le_high = !compare_values_lt(hi, v);
        return Value::boolean((ge_low && le_high) ^ btw->negated);
    }
    if (const auto* agg = std::get_if<sql::ExprAggregate>(&expr.node)) {
        if (!group_rows) {
            throw DbError::execution("Aggregate function not allowed in this context");
        }
        return eval_aggregate(agg->func, agg->arg, *group_rows, schema);
    }
    throw DbError::internal("Unhandled expression variant");
}

Value Executor::eval_binop(const Value& lv, sql::BinaryOperator op, const Value& rv) const {
    if (op == sql::BinaryOperator::And) {
        return Value::boolean(as_bool(lv) && as_bool(rv));
    }
    if (op == sql::BinaryOperator::Or) {
        return Value::boolean(as_bool(lv) || as_bool(rv));
    }
    if (lv.is_null() || rv.is_null()) {
        return Value::boolean(false);
    }

    if (lv.is_integer() && rv.is_integer()) {
        return Value::boolean(apply_cmp(lv.as_integer(), rv.as_integer(), op));
    }
    if (lv.is_real() && rv.is_real()) {
        return Value::boolean(apply_cmp(lv.as_real(), rv.as_real(), op));
    }
    if (lv.is_integer() && rv.is_real()) {
        return Value::boolean(apply_cmp(static_cast<double>(lv.as_integer()), rv.as_real(), op));
    }
    if (lv.is_real() && rv.is_integer()) {
        return Value::boolean(apply_cmp(lv.as_real(), static_cast<double>(rv.as_integer()), op));
    }
    if (lv.is_text() && rv.is_text()) {
        return Value::boolean(apply_cmp(lv.as_text(), rv.as_text(), op));
    }
    if (lv.is_boolean() && rv.is_boolean()) {
        return Value::boolean(apply_cmp(lv.as_boolean(), rv.as_boolean(), op));
    }
    throw DbError::execution("Cannot compare " + lv.to_string() + " and " + rv.to_string());
}

bool Executor::as_bool(const Value& v) const {
    if (!v.is_boolean()) throw DbError::execution("Expected boolean, got " + v.to_string());
    return v.as_boolean();
}

catalog::TableSchema Executor::get_schema(const std::string& table_name) {
    auto schema = catalog::Catalog::get_table(pager_, table_name);
    if (!schema.has_value()) throw DbError::table_not_found(table_name);
    return *schema;
}

void Executor::update_table_root(const std::string& table_name, uint32_t new_root) {
    catalog::TableSchema schema = get_schema(table_name);
    schema.root_page = new_root;
    catalog::Catalog::update_table(pager_, schema);
}

}  // namespace minidb::engine
