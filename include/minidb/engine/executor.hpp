#pragma once

#include <string>
#include <variant>
#include <vector>

#include "minidb/catalog/schema.hpp"
#include "minidb/sql/ast.hpp"
#include "minidb/storage/pager.hpp"
#include "minidb/types.hpp"

namespace minidb::engine {

struct ResultCreated {
    std::string table_name;
};
struct ResultInserted {
    size_t count = 0;
};
struct ResultSelected {
    std::vector<std::string> columns;
    std::vector<std::vector<Value>> rows;
};
struct ResultUpdated {
    size_t count = 0;
};
struct ResultDeleted {
    size_t count = 0;
};
struct ResultDropped {
    std::string table_name;
};
struct ResultAltered {
    std::string table_name;
};
struct ResultExecuted {};

using ExecutionResult = std::variant<
    ResultCreated,
    ResultInserted,
    ResultSelected,
    ResultUpdated,
    ResultDeleted,
    ResultDropped,
    ResultAltered,
    ResultExecuted
>;

/// Executes parsed SQL statements against the storage engine.
class Executor {
public:
    explicit Executor(storage::Pager& pager) : pager_(pager) {}

    ExecutionResult execute(const sql::Statement& stmt);

private:
    ExecutionResult exec_create_table(const sql::CreateTableStatement& ct);
    ExecutionResult exec_drop_table(const sql::DropTableStatement& dt);
    ExecutionResult exec_alter_table(const sql::AlterTableStatement& at);
    ExecutionResult exec_insert(const sql::InsertStatement& ins);
    ExecutionResult exec_select(const sql::SelectStatement& sel);
    ExecutionResult exec_update(const sql::UpdateStatement& upd);
    ExecutionResult exec_delete(const sql::DeleteStatement& del);

    std::vector<Value> resolve_row_values(const catalog::TableSchema& schema,
                                          const std::vector<std::string>& columns,
                                          const std::vector<sql::ExprPtr>& exprs) const;
    Value eval_literal(const sql::Expression& expr) const;
    std::vector<uint8_t> make_key(const catalog::TableSchema& schema,
                                  const std::vector<Value>& values) const;

    bool eval_where(const sql::Expression& expr,
                    const Row& row,
                    const catalog::TableSchema& schema) const;
    Value eval_expr(const sql::Expression& expr,
                    const Row& row,
                    const catalog::TableSchema& schema,
                    const std::vector<Row>* group_rows) const;
    Value eval_binop(const Value& lv, sql::BinaryOperator op, const Value& rv) const;
    bool as_bool(const Value& v) const;

    catalog::TableSchema get_schema(const std::string& table_name);
    void update_table_root(const std::string& table_name, uint32_t new_root);

    storage::Pager& pager_;
};

}  // namespace minidb::engine
