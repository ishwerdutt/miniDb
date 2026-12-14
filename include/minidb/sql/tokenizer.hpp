#pragma once

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace minidb::sql {

enum class TokenType {
    // Original keywords
    Select, From, Where, Insert, Into, Values, Update, Set, Delete,
    Create, Table, Primary, Key, Not, Null, And, Or, True, False,

    // Phase 1: ORDER BY, LIMIT, OFFSET, DISTINCT
    Order, By, Limit, Offset, Asc, Desc, Distinct,

    // Phase 2: Aggregates, GROUP BY, HAVING, AS
    As, Count, Sum, Avg, Min, Max, Group, Having,

    // Phase 3: LIKE, IS, IN, BETWEEN
    Like, Is, In, Between,

    // Phase 4: DDL extensions
    Drop, Alter, Add, Column, Rename, To, If, Exists, Autoincrement,

    // Phase 6: Transactions
    Begin, Commit, Rollback, Transaction,

    // Identifiers & literals
    Identifier, IntegerLiteral, RealLiteral, StringLiteral,

    // Punctuation
    LeftParen, RightParen, Comma, Semicolon, Asterisk, Dot,

    // Operators
    Equals, NotEquals, LessThan, GreaterThan, LessEqual, GreaterEqual,

    // Special
    Percent, Underscore,

    Eof,
};

struct Token {
    TokenType type;
    std::variant<std::monostate, int64_t, double, std::string> literal{};

    static Token simple(TokenType t) { return Token{t, std::monostate{}}; }
    static Token ident(std::string s) { return Token{TokenType::Identifier, std::move(s)}; }
    static Token integer(int64_t v) { return Token{TokenType::IntegerLiteral, v}; }
    static Token real(double v) { return Token{TokenType::RealLiteral, v}; }
    static Token str(std::string s) { return Token{TokenType::StringLiteral, std::move(s)}; }

    bool operator==(const Token& other) const = default;
    std::string to_string() const;
};

std::string token_type_to_string(TokenType t);

/// Breaks a SQL string into a sequence of Tokens.
class Tokenizer {
public:
    explicit Tokenizer(std::string input) : input_(std::move(input)) {}
    std::vector<Token> tokenize();

private:
    char peek() const;
    char advance();
    bool has_more() const;
    void skip_whitespace();

    Token next_token();
    Token read_string();
    Token read_number();
    Token read_identifier_or_keyword();

    std::string input_;
    size_t pos_ = 0;
};

}  // namespace minidb::sql
