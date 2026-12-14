#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "minidb/types.hpp"

namespace minidb::sql {

enum class AggFunc { Count, Sum, Avg, Min, Max };

struct AggArg {
    bool is_wildcard = false;
    std::string column;

    static AggArg wildcard() { return AggArg{true, ""}; }
    static AggArg col(std::string name) { return AggArg{false, std::move(name)}; }
};

enum class BinaryOperator { Eq, NotEq, Lt, Gt, LtEq, GtEq, And, Or };

using LiteralValue = std::variant<std::monostate, int64_t, double, std::string, bool>;

struct Expression;
using ExprPtr = std::unique_ptr<Expression>;

struct ExprLiteral {
    LiteralValue value;
};
struct ExprColumnRef {
    std::string name;
};
struct ExprBinaryOp {
    ExprPtr left;
    BinaryOperator op;
    ExprPtr right;
};
struct ExprUnaryNot {
    ExprPtr inner;
};
struct ExprLike {
    ExprPtr expr;
    std::string pattern;
    bool negated = false;
};
struct ExprIsNull {
    ExprPtr expr;
    bool negated = false;
};
struct ExprInList {
    ExprPtr expr;
    std::vector<ExprPtr> list;
    bool negated = false;
};
struct ExprBetween {
    ExprPtr expr;
    ExprPtr low;
    ExprPtr high;
    bool negated = false;
};
struct ExprAggregate {
    AggFunc func;
    AggArg arg;
};

struct Expression {
    std::variant<
        ExprLiteral,
        ExprColumnRef,
        ExprBinaryOp,
        ExprUnaryNot,
        ExprLike,
        ExprIsNull,
        ExprInList,
        ExprBetween,
        ExprAggregate
    > node;

    static ExprPtr make_literal(LiteralValue v) {
        return std::make_unique<Expression>(Expression{ExprLiteral{std::move(v)}});
    }
    static ExprPtr make_column(std::string name) {
        return std::make_unique<Expression>(Expression{ExprColumnRef{std::move(name)}});
    }
    static ExprPtr make_binary(ExprPtr left, BinaryOperator op, ExprPtr right) {
        return std::make_unique<Expression>(
            Expression{ExprBinaryOp{std::move(left), op, std::move(right)}});
    }
    static ExprPtr make_not(ExprPtr inner) {
        return std::make_unique<Expression>(Expression{ExprUnaryNot{std::move(inner)}});
    }
    static ExprPtr make_like(ExprPtr expr, std::string pattern, bool negated) {
        return std::make_unique<Expression>(
            Expression{ExprLike{std::move(expr), std::move(pattern), negated}});
    }
    static ExprPtr make_is_null(ExprPtr expr, bool negated) {
        return std::make_unique<Expression>(Expression{ExprIsNull{std::move(expr), negated}});
    }
    static ExprPtr make_in_list(ExprPtr expr, std::vector<ExprPtr> list, bool negated) {
        return std::make_unique<Expression>(
            Expression{ExprInList{std::move(expr), std::move(list), negated}});
    }
    static ExprPtr make_between(ExprPtr expr, ExprPtr low, ExprPtr high, bool negated) {
        return std::make_unique<Expression>(
            Expression{ExprBetween{std::move(expr), std::move(low), std::move(high), negated}});
    }
    static ExprPtr make_aggregate(AggFunc func, AggArg arg) {
        return std::make_unique<Expression>(Expression{ExprAggregate{func, std::move(arg)}});
    }
};

struct ColumnDef {
    std::string name;
    DataType data_type;
    bool is_primary_key = false;
    bool is_nullable = true;
    bool is_autoincrement = false;
};

struct CreateTableStatement {
    std::string table_name;
    std::vector<ColumnDef> columns;
    bool if_not_exists = false;
};

struct DropTableStatement {
    std::string table_name;
    bool if_exists = false;
};

struct AlterAddColumn {
    ColumnDef column;
};
struct AlterRenameTable {
    std::string new_name;
};
struct AlterRenameColumn {
    std::string old_name;
    std::string new_name;
};

using AlterAction = std::variant<AlterAddColumn, AlterRenameTable, AlterRenameColumn>;

struct AlterTableStatement {
    std::string table_name;
    AlterAction action;
};

struct InsertStatement {
    std::string table_name;
    std::vector<std::string> columns;
    std::vector<std::vector<ExprPtr>> value_rows;
};

struct SelectAllColumns {};
struct SelectColumn {
    std::string name;
    std::optional<std::string> alias;
};
struct SelectAggregate {
    AggFunc func;
    AggArg arg;
    std::optional<std::string> alias;
};

using SelectItem = std::variant<SelectAllColumns, SelectColumn, SelectAggregate>;

struct OrderByItem {
    std::string column;
    bool descending = false;
};

struct SelectStatement {
    std::string table_name;
    std::vector<SelectItem> columns;
    bool distinct = false;
    ExprPtr where_clause;
    std::vector<std::string> group_by;
    ExprPtr having;
    std::vector<OrderByItem> order_by;
    ExprPtr limit;
    ExprPtr offset;
};

struct Assignment {
    std::string column;
    ExprPtr value;
};

struct UpdateStatement {
    std::string table_name;
    std::vector<Assignment> assignments;
    ExprPtr where_clause;
};

struct DeleteStatement {
    std::string table_name;
    ExprPtr where_clause;
};

struct BeginStatement {};
struct CommitStatement {};
struct RollbackStatement {};

using Statement = std::variant<
    CreateTableStatement,
    InsertStatement,
    SelectStatement,
    UpdateStatement,
    DeleteStatement,
    DropTableStatement,
    AlterTableStatement,
    BeginStatement,
    CommitStatement,
    RollbackStatement
>;

}  // namespace minidb::sql
