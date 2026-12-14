#pragma once

#include <stdexcept>
#include <string>

namespace minidb {

enum class ErrorKind {
    Syntax,
    Parse,
    Execution,
    Storage,
    Io,
    TableNotFound,
    ColumnNotFound,
    DuplicateTable,
    TypeMismatch,
    PrimaryKeyViolation,
    Internal,
};

/// Unified exception type for the MiniDB engine.
class DbError : public std::runtime_error {
public:
    DbError(ErrorKind kind, const std::string& message)
        : std::runtime_error(message), kind_(kind) {}

    ErrorKind kind() const noexcept { return kind_; }

    static DbError syntax(const std::string& msg) {
        return DbError(ErrorKind::Syntax, "Syntax error: " + msg);
    }
    static DbError parse(const std::string& msg) {
        return DbError(ErrorKind::Parse, "Parse error: " + msg);
    }
    static DbError execution(const std::string& msg) {
        return DbError(ErrorKind::Execution, "Execution error: " + msg);
    }
    static DbError storage(const std::string& msg) {
        return DbError(ErrorKind::Storage, "Storage error: " + msg);
    }
    static DbError io(const std::string& msg) {
        return DbError(ErrorKind::Io, "I/O error: " + msg);
    }
    static DbError table_not_found(const std::string& table) {
        return DbError(ErrorKind::TableNotFound, "Table not found: '" + table + "'");
    }
    static DbError column_not_found(const std::string& col) {
        return DbError(ErrorKind::ColumnNotFound, "Column not found: '" + col + "'");
    }
    static DbError duplicate_table(const std::string& table) {
        return DbError(ErrorKind::DuplicateTable, "Table already exists: '" + table + "'");
    }
    static DbError type_mismatch(const std::string& expected, const std::string& got) {
        return DbError(ErrorKind::TypeMismatch,
                       "Type mismatch: expected " + expected + ", got " + got);
    }
    static DbError primary_key_violation(const std::string& table) {
        return DbError(ErrorKind::PrimaryKeyViolation,
                       "Primary key violation: duplicate key in table '" + table + "'");
    }
    static DbError internal(const std::string& msg) {
        return DbError(ErrorKind::Internal, "Internal error: " + msg);
    }

private:
    ErrorKind kind_;
};

}  // namespace minidb
