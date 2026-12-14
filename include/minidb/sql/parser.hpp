#pragma once

#include <optional>
#include <string>
#include <vector>

#include "minidb/sql/ast.hpp"
#include "minidb/sql/tokenizer.hpp"

namespace minidb::sql {

/// Recursive-descent SQL parser.
class Parser {
public:
    explicit Parser(std::vector<Token> tokens) : tokens_(std::move(tokens)) {}
    Statement parse();

private:
    const Token& peek() const;
    const Token& peek_nth(size_t n) const;
    const Token& advance();
    void expect(TokenType expected);
    std::string expect_identifier();
    std::string expect_name();

    Statement parse_create_table();
    Statement parse_drop_table();
    Statement parse_alter_table();
    Statement parse_begin();
    Statement parse_insert();
    Statement parse_select();
    std::vector<SelectItem> parse_select_items();
    SelectItem parse_select_item();
    std::optional<std::string> parse_optional_alias();
    Statement parse_update();
    Statement parse_delete();

    ExprPtr parse_expression();
    ExprPtr parse_or();
    ExprPtr parse_and();
    ExprPtr parse_comparison();
    ExprPtr parse_primary();

    std::vector<Token> tokens_;
    size_t pos_ = 0;
    Token eof_token_ = Token::simple(TokenType::Eof);
};

}  // namespace minidb::sql
