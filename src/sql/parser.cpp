#include "minidb/sql/parser.hpp"

#include "minidb/error.hpp"

namespace minidb::sql {

const Token& Parser::peek() const {
    return pos_ < tokens_.size() ? tokens_[pos_] : eof_token_;
}

const Token& Parser::peek_nth(size_t n) const {
    const size_t idx = pos_ + n;
    return idx < tokens_.size() ? tokens_[idx] : eof_token_;
}

const Token& Parser::advance() {
    if (pos_ < tokens_.size()) {
        return tokens_[pos_++];
    }
    return eof_token_;
}

void Parser::expect(TokenType expected) {
    const Token& tok = advance();
    if (tok.type != expected) {
        throw DbError::parse("Expected " + token_type_to_string(expected) + ", got " + tok.to_string());
    }
}

std::string Parser::expect_identifier() {
    const Token& tok = advance();
    switch (tok.type) {
        case TokenType::Identifier: return std::get<std::string>(tok.literal);
        case TokenType::Asc: return "asc";
        case TokenType::Desc: return "desc";
        case TokenType::Key: return "key";
        case TokenType::Column: return "column";
        case TokenType::Transaction: return "transaction";
        case TokenType::Count: return "count";
        case TokenType::Sum: return "sum";
        case TokenType::Avg: return "avg";
        case TokenType::Min: return "min";
        case TokenType::Max: return "max";
        default:
            throw DbError::parse("Expected identifier, got " + tok.to_string());
    }
}

std::string Parser::expect_name() {
    const Token& tok = advance();
    switch (tok.type) {
        case TokenType::Identifier: return std::get<std::string>(tok.literal);
        case TokenType::Count: return "count";
        case TokenType::Sum: return "sum";
        case TokenType::Avg: return "avg";
        case TokenType::Min: return "min";
        case TokenType::Max: return "max";
        case TokenType::Key: return "key";
        case TokenType::Column: return "column";
        case TokenType::Transaction: return "transaction";
        default:
            throw DbError::parse("Expected name, got " + tok.to_string());
    }
}

Statement Parser::parse() {
    Statement stmt = [&]() -> Statement {
        switch (peek().type) {
            case TokenType::Select: return parse_select();
            case TokenType::Insert: return parse_insert();
            case TokenType::Create: return parse_create_table();
            case TokenType::Update: return parse_update();
            case TokenType::Delete: return parse_delete();
            case TokenType::Drop: return parse_drop_table();
            case TokenType::Alter: return parse_alter_table();
            case TokenType::Begin: return parse_begin();
            case TokenType::Commit: advance(); return CommitStatement{};
            case TokenType::Rollback: advance(); return RollbackStatement{};
            default:
                throw DbError::parse("Unexpected token: " + peek().to_string());
        }
    }();
    if (peek().type == TokenType::Semicolon) advance();
    return stmt;
}

Statement Parser::parse_create_table() {
    expect(TokenType::Create);
    expect(TokenType::Table);

    bool if_not_exists = false;
    if (peek().type == TokenType::If) {
        advance();
        expect(TokenType::Not);
        expect(TokenType::Exists);
        if_not_exists = true;
    }

    std::string table_name = expect_identifier();
    expect(TokenType::LeftParen);

    std::vector<ColumnDef> columns;
    while (true) {
        std::string col_name = expect_identifier();
        std::string type_name = expect_identifier();
        DataType data_type = data_type_from_str(type_name);

        bool is_primary_key = false;
        bool is_nullable = true;
        bool is_autoincrement = false;

        while (true) {
            if (peek().type == TokenType::Primary) {
                advance();
                expect(TokenType::Key);
                is_primary_key = true;
                is_nullable = false;
            } else if (peek().type == TokenType::Not) {
                advance();
                expect(TokenType::Null);
                is_nullable = false;
            } else if (peek().type == TokenType::Autoincrement) {
                advance();
                is_autoincrement = true;
            } else {
                break;
            }
        }

        columns.push_back(ColumnDef{
            std::move(col_name), data_type, is_primary_key, is_nullable, is_autoincrement});
        if (peek().type == TokenType::Comma) {
            advance();
        } else {
            break;
        }
    }
    expect(TokenType::RightParen);
    return CreateTableStatement{std::move(table_name), std::move(columns), if_not_exists};
}

Statement Parser::parse_drop_table() {
    expect(TokenType::Drop);
    expect(TokenType::Table);
    bool if_exists = false;
    if (peek().type == TokenType::If) {
        advance();
        expect(TokenType::Exists);
        if_exists = true;
    }
    std::string table_name = expect_identifier();
    return DropTableStatement{std::move(table_name), if_exists};
}

Statement Parser::parse_alter_table() {
    expect(TokenType::Alter);
    expect(TokenType::Table);
    std::string table_name = expect_identifier();

    AlterAction action = [&]() -> AlterAction {
        if (peek().type == TokenType::Add) {
            advance();
            if (peek().type == TokenType::Column) advance();
            std::string col_name = expect_identifier();
            std::string type_name = expect_identifier();
            DataType dt = data_type_from_str(type_name);
            bool is_nullable = true;
            if (peek().type == TokenType::Not) {
                advance();
                expect(TokenType::Null);
                is_nullable = false;
            }
            return AlterAddColumn{
                ColumnDef{std::move(col_name), dt, false, is_nullable, false}};
        }
        if (peek().type == TokenType::Rename) {
            advance();
            if (peek().type == TokenType::To) {
                advance();
                return AlterRenameTable{expect_identifier()};
            }
            if (peek().type == TokenType::Column) {
                advance();
                std::string old_name = expect_identifier();
                expect(TokenType::To);
                std::string new_name = expect_identifier();
                return AlterRenameColumn{std::move(old_name), std::move(new_name)};
            }
            std::string old_name = expect_identifier();
            expect(TokenType::To);
            std::string new_name = expect_identifier();
            return AlterRenameColumn{std::move(old_name), std::move(new_name)};
        }
        throw DbError::parse("Expected ADD or RENAME after ALTER TABLE, got " + peek().to_string());
    }();

    return AlterTableStatement{std::move(table_name), std::move(action)};
}

Statement Parser::parse_begin() {
    expect(TokenType::Begin);
    if (peek().type == TokenType::Transaction) advance();
    return BeginStatement{};
}

Statement Parser::parse_insert() {
    expect(TokenType::Insert);
    expect(TokenType::Into);
    std::string table_name = expect_identifier();

    std::vector<std::string> columns;
    if (peek().type == TokenType::LeftParen) {
        advance();
        while (true) {
            columns.push_back(expect_identifier());
            if (peek().type == TokenType::Comma) advance();
            else break;
        }
        expect(TokenType::RightParen);
    }

    expect(TokenType::Values);

    std::vector<std::vector<ExprPtr>> value_rows;
    while (true) {
        expect(TokenType::LeftParen);
        std::vector<ExprPtr> values;
        while (true) {
            values.push_back(parse_expression());
            if (peek().type == TokenType::Comma) advance();
            else break;
        }
        expect(TokenType::RightParen);
        value_rows.push_back(std::move(values));
        if (peek().type == TokenType::Comma) advance();
        else break;
    }

    return InsertStatement{std::move(table_name), std::move(columns), std::move(value_rows)};
}

Statement Parser::parse_select() {
    expect(TokenType::Select);

    bool distinct = false;
    if (peek().type == TokenType::Distinct) {
        advance();
        distinct = true;
    }

    auto columns = parse_select_items();

    expect(TokenType::From);
    std::string table_name = expect_identifier();

    ExprPtr where_clause;
    if (peek().type == TokenType::Where) {
        advance();
        where_clause = parse_expression();
    }

    std::vector<std::string> group_by;
    if (peek().type == TokenType::Group) {
        advance();
        expect(TokenType::By);
        while (true) {
            group_by.push_back(expect_identifier());
            if (peek().type == TokenType::Comma) advance();
            else break;
        }
    }

    ExprPtr having;
    if (peek().type == TokenType::Having) {
        advance();
        having = parse_expression();
    }

    std::vector<OrderByItem> order_by;
    if (peek().type == TokenType::Order) {
        advance();
        expect(TokenType::By);
        while (true) {
            std::string col = expect_identifier();
            bool descending = false;
            if (peek().type == TokenType::Desc) {
                advance();
                descending = true;
            } else if (peek().type == TokenType::Asc) {
                advance();
            }
            order_by.push_back(OrderByItem{std::move(col), descending});
            if (peek().type == TokenType::Comma) advance();
            else break;
        }
    }

    ExprPtr limit;
    if (peek().type == TokenType::Limit) {
        advance();
        limit = parse_expression();
    }

    ExprPtr offset;
    if (peek().type == TokenType::Offset) {
        advance();
        offset = parse_expression();
    }

    return SelectStatement{
        std::move(table_name),
        std::move(columns),
        distinct,
        std::move(where_clause),
        std::move(group_by),
        std::move(having),
        std::move(order_by),
        std::move(limit),
        std::move(offset),
    };
}

std::vector<SelectItem> Parser::parse_select_items() {
    std::vector<SelectItem> items;
    while (true) {
        items.push_back(parse_select_item());
        if (peek().type == TokenType::Comma) advance();
        else break;
    }
    return items;
}

SelectItem Parser::parse_select_item() {
    if (peek().type == TokenType::Asterisk) {
        advance();
        return SelectAllColumns{};
    }

    std::optional<AggFunc> agg;
    switch (peek().type) {
        case TokenType::Count: agg = AggFunc::Count; break;
        case TokenType::Sum: agg = AggFunc::Sum; break;
        case TokenType::Avg: agg = AggFunc::Avg; break;
        case TokenType::Min: agg = AggFunc::Min; break;
        case TokenType::Max: agg = AggFunc::Max; break;
        default: break;
    }

    if (agg.has_value() && peek_nth(1).type == TokenType::LeftParen) {
        advance();
        expect(TokenType::LeftParen);
        AggArg arg = (peek().type == TokenType::Asterisk)
                         ? (advance(), AggArg::wildcard())
                         : AggArg::col(expect_identifier());
        expect(TokenType::RightParen);
        auto alias = parse_optional_alias();
        return SelectAggregate{*agg, std::move(arg), std::move(alias)};
    }

    std::string name = expect_identifier();
    auto alias = parse_optional_alias();
    return SelectColumn{std::move(name), std::move(alias)};
}

std::optional<std::string> Parser::parse_optional_alias() {
    if (peek().type == TokenType::As) {
        advance();
        return expect_name();
    }
    return std::nullopt;
}

Statement Parser::parse_update() {
    expect(TokenType::Update);
    std::string table_name = expect_identifier();
    expect(TokenType::Set);

    std::vector<Assignment> assignments;
    while (true) {
        std::string col = expect_identifier();
        expect(TokenType::Equals);
        ExprPtr val = parse_expression();
        assignments.push_back(Assignment{std::move(col), std::move(val)});
        if (peek().type == TokenType::Comma) advance();
        else break;
    }

    ExprPtr where_clause;
    if (peek().type == TokenType::Where) {
        advance();
        where_clause = parse_expression();
    }

    return UpdateStatement{std::move(table_name), std::move(assignments), std::move(where_clause)};
}

Statement Parser::parse_delete() {
    expect(TokenType::Delete);
    expect(TokenType::From);
    std::string table_name = expect_identifier();

    ExprPtr where_clause;
    if (peek().type == TokenType::Where) {
        advance();
        where_clause = parse_expression();
    }

    return DeleteStatement{std::move(table_name), std::move(where_clause)};
}

ExprPtr Parser::parse_expression() {
    return parse_or();
}

ExprPtr Parser::parse_or() {
    ExprPtr left = parse_and();
    while (peek().type == TokenType::Or) {
        advance();
        ExprPtr right = parse_and();
        left = Expression::make_binary(std::move(left), BinaryOperator::Or, std::move(right));
    }
    return left;
}

ExprPtr Parser::parse_and() {
    ExprPtr left = parse_comparison();
    while (peek().type == TokenType::And) {
        advance();
        ExprPtr right = parse_comparison();
        left = Expression::make_binary(std::move(left), BinaryOperator::And, std::move(right));
    }
    return left;
}

ExprPtr Parser::parse_comparison() {
    ExprPtr left = parse_primary();

    if (peek().type == TokenType::Is) {
        advance();
        bool negated = false;
        if (peek().type == TokenType::Not) {
            advance();
            negated = true;
        }
        expect(TokenType::Null);
        return Expression::make_is_null(std::move(left), negated);
    }

    bool negated_prefix = false;
    if (peek().type == TokenType::Not) {
        const TokenType next_t = peek_nth(1).type;
        if (next_t == TokenType::Like || next_t == TokenType::In || next_t == TokenType::Between) {
            advance();
            negated_prefix = true;
        }
    }

    if (peek().type == TokenType::Like) {
        advance();
        const Token& pat_tok = advance();
        if (pat_tok.type != TokenType::StringLiteral) {
            throw DbError::parse("LIKE expects a string pattern");
        }
        return Expression::make_like(std::move(left), std::get<std::string>(pat_tok.literal), negated_prefix);
    }

    if (peek().type == TokenType::In) {
        advance();
        expect(TokenType::LeftParen);
        std::vector<ExprPtr> list;
        while (true) {
            list.push_back(parse_expression());
            if (peek().type == TokenType::Comma) advance();
            else break;
        }
        expect(TokenType::RightParen);
        return Expression::make_in_list(std::move(left), std::move(list), negated_prefix);
    }

    if (peek().type == TokenType::Between) {
        advance();
        ExprPtr low = parse_primary();
        expect(TokenType::And);
        ExprPtr high = parse_primary();
        return Expression::make_between(std::move(left), std::move(low), std::move(high), negated_prefix);
    }

    std::optional<BinaryOperator> op;
    switch (peek().type) {
        case TokenType::Equals: op = BinaryOperator::Eq; break;
        case TokenType::NotEquals: op = BinaryOperator::NotEq; break;
        case TokenType::LessThan: op = BinaryOperator::Lt; break;
        case TokenType::GreaterThan: op = BinaryOperator::Gt; break;
        case TokenType::LessEqual: op = BinaryOperator::LtEq; break;
        case TokenType::GreaterEqual: op = BinaryOperator::GtEq; break;
        default: break;
    }

    if (op.has_value()) {
        advance();
        ExprPtr right = parse_primary();
        return Expression::make_binary(std::move(left), *op, std::move(right));
    }
    return left;
}

ExprPtr Parser::parse_primary() {
    std::optional<AggFunc> agg;
    switch (peek().type) {
        case TokenType::Count: agg = AggFunc::Count; break;
        case TokenType::Sum: agg = AggFunc::Sum; break;
        case TokenType::Avg: agg = AggFunc::Avg; break;
        case TokenType::Min: agg = AggFunc::Min; break;
        case TokenType::Max: agg = AggFunc::Max; break;
        default: break;
    }
    if (agg.has_value() && peek_nth(1).type == TokenType::LeftParen) {
        advance();
        expect(TokenType::LeftParen);
        AggArg arg = (peek().type == TokenType::Asterisk)
                         ? (advance(), AggArg::wildcard())
                         : AggArg::col(expect_identifier());
        expect(TokenType::RightParen);
        return Expression::make_aggregate(*agg, std::move(arg));
    }

    const Token& tok = advance();
    switch (tok.type) {
        case TokenType::IntegerLiteral:
            return Expression::make_literal(std::get<int64_t>(tok.literal));
        case TokenType::RealLiteral:
            return Expression::make_literal(std::get<double>(tok.literal));
        case TokenType::StringLiteral:
            return Expression::make_literal(std::get<std::string>(tok.literal));
        case TokenType::True:
            return Expression::make_literal(true);
        case TokenType::False:
            return Expression::make_literal(false);
        case TokenType::Null:
            return Expression::make_literal(std::monostate{});
        case TokenType::Identifier:
            return Expression::make_column(std::get<std::string>(tok.literal));
        case TokenType::Not:
            return Expression::make_not(parse_primary());
        case TokenType::LeftParen: {
            ExprPtr expr = parse_expression();
            expect(TokenType::RightParen);
            return expr;
        }
        default:
            throw DbError::parse("Unexpected token in expression: " + tok.to_string());
    }
}

}  // namespace minidb::sql
