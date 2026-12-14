#include "minidb/sql/tokenizer.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>

#include "minidb/error.hpp"

namespace minidb::sql {

namespace {

std::string to_upper_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

}  // namespace

std::string token_type_to_string(TokenType t) {
    switch (t) {
        case TokenType::Select: return "SELECT";
        case TokenType::From: return "FROM";
        case TokenType::Where: return "WHERE";
        case TokenType::Insert: return "INSERT";
        case TokenType::Into: return "INTO";
        case TokenType::Values: return "VALUES";
        case TokenType::Update: return "UPDATE";
        case TokenType::Set: return "SET";
        case TokenType::Delete: return "DELETE";
        case TokenType::Create: return "CREATE";
        case TokenType::Table: return "TABLE";
        case TokenType::Primary: return "PRIMARY";
        case TokenType::Key: return "KEY";
        case TokenType::Not: return "NOT";
        case TokenType::Null: return "NULL";
        case TokenType::And: return "AND";
        case TokenType::Or: return "OR";
        case TokenType::True: return "TRUE";
        case TokenType::False: return "FALSE";
        case TokenType::Order: return "ORDER";
        case TokenType::By: return "BY";
        case TokenType::Limit: return "LIMIT";
        case TokenType::Offset: return "OFFSET";
        case TokenType::Asc: return "ASC";
        case TokenType::Desc: return "DESC";
        case TokenType::Distinct: return "DISTINCT";
        case TokenType::As: return "AS";
        case TokenType::Count: return "COUNT";
        case TokenType::Sum: return "SUM";
        case TokenType::Avg: return "AVG";
        case TokenType::Min: return "MIN";
        case TokenType::Max: return "MAX";
        case TokenType::Group: return "GROUP";
        case TokenType::Having: return "HAVING";
        case TokenType::Like: return "LIKE";
        case TokenType::Is: return "IS";
        case TokenType::In: return "IN";
        case TokenType::Between: return "BETWEEN";
        case TokenType::Drop: return "DROP";
        case TokenType::Alter: return "ALTER";
        case TokenType::Add: return "ADD";
        case TokenType::Column: return "COLUMN";
        case TokenType::Rename: return "RENAME";
        case TokenType::To: return "TO";
        case TokenType::If: return "IF";
        case TokenType::Exists: return "EXISTS";
        case TokenType::Autoincrement: return "AUTOINCREMENT";
        case TokenType::Begin: return "BEGIN";
        case TokenType::Commit: return "COMMIT";
        case TokenType::Rollback: return "ROLLBACK";
        case TokenType::Transaction: return "TRANSACTION";
        case TokenType::Identifier: return "IDENTIFIER";
        case TokenType::IntegerLiteral: return "INTEGER";
        case TokenType::RealLiteral: return "REAL";
        case TokenType::StringLiteral: return "STRING";
        case TokenType::LeftParen: return "(";
        case TokenType::RightParen: return ")";
        case TokenType::Comma: return ",";
        case TokenType::Semicolon: return ";";
        case TokenType::Asterisk: return "*";
        case TokenType::Dot: return ".";
        case TokenType::Equals: return "=";
        case TokenType::NotEquals: return "!=";
        case TokenType::LessThan: return "<";
        case TokenType::GreaterThan: return ">";
        case TokenType::LessEqual: return "<=";
        case TokenType::GreaterEqual: return ">=";
        case TokenType::Percent: return "%";
        case TokenType::Underscore: return "_";
        case TokenType::Eof: return "EOF";
    }
    return "UNKNOWN";
}

std::string Token::to_string() const {
    switch (type) {
        case TokenType::Identifier:
            return "'" + std::get<std::string>(literal) + "'";
        case TokenType::IntegerLiteral:
            return std::to_string(std::get<int64_t>(literal));
        case TokenType::RealLiteral: {
            std::ostringstream oss;
            oss << std::get<double>(literal);
            return oss.str();
        }
        case TokenType::StringLiteral:
            return "\"" + std::get<std::string>(literal) + "\"";
        default:
            return token_type_to_string(type);
    }
}

bool Tokenizer::has_more() const {
    return pos_ < input_.size();
}

char Tokenizer::peek() const {
    return has_more() ? input_[pos_] : '\0';
}

char Tokenizer::advance() {
    if (!has_more()) return '\0';
    return input_[pos_++];
}

void Tokenizer::skip_whitespace() {
    while (has_more() && std::isspace(static_cast<unsigned char>(peek()))) {
        advance();
    }
}

std::vector<Token> Tokenizer::tokenize() {
    std::vector<Token> tokens;
    while (true) {
        Token tok = next_token();
        if (tok.type == TokenType::Eof) {
            tokens.push_back(std::move(tok));
            break;
        }
        tokens.push_back(std::move(tok));
    }
    return tokens;
}

Token Tokenizer::next_token() {
    skip_whitespace();
    if (!has_more()) {
        return Token::simple(TokenType::Eof);
    }

    const char ch = peek();
    switch (ch) {
        case '(': advance(); return Token::simple(TokenType::LeftParen);
        case ')': advance(); return Token::simple(TokenType::RightParen);
        case ',': advance(); return Token::simple(TokenType::Comma);
        case ';': advance(); return Token::simple(TokenType::Semicolon);
        case '*': advance(); return Token::simple(TokenType::Asterisk);
        case '.': advance(); return Token::simple(TokenType::Dot);
        case '%': advance(); return Token::simple(TokenType::Percent);
        case '=': advance(); return Token::simple(TokenType::Equals);
        case '-': {
            advance();
            if (has_more() && peek() == '-') {
                advance();
                while (has_more()) {
                    if (advance() == '\n') break;
                }
                return next_token();
            }
            throw DbError::syntax("Unexpected character: '-'");
        }
        case '!': {
            advance();
            if (has_more() && peek() == '=') {
                advance();
                return Token::simple(TokenType::NotEquals);
            }
            throw DbError::syntax("Expected '=' after '!'");
        }
        case '<': {
            advance();
            if (has_more() && peek() == '=') {
                advance();
                return Token::simple(TokenType::LessEqual);
            }
            if (has_more() && peek() == '>') {
                advance();
                return Token::simple(TokenType::NotEquals);
            }
            return Token::simple(TokenType::LessThan);
        }
        case '>': {
            advance();
            if (has_more() && peek() == '=') {
                advance();
                return Token::simple(TokenType::GreaterEqual);
            }
            return Token::simple(TokenType::GreaterThan);
        }
        case '\'':
            return read_string();
        default:
            if (std::isdigit(static_cast<unsigned char>(ch))) {
                return read_number();
            }
            if (std::isalpha(static_cast<unsigned char>(ch)) || ch == '_') {
                return read_identifier_or_keyword();
            }
            throw DbError::syntax(std::string("Unexpected character: '") + ch + "'");
    }
}

Token Tokenizer::read_string() {
    advance();  // opening quote
    std::string s;
    while (true) {
        if (!has_more()) {
            throw DbError::syntax("Unterminated string literal");
        }
        const char ch = advance();
        if (ch == '\'') {
            if (has_more() && peek() == '\'') {
                advance();
                s.push_back('\'');
            } else {
                break;
            }
        } else {
            s.push_back(ch);
        }
    }
    return Token::str(std::move(s));
}

Token Tokenizer::read_number() {
    const size_t start = pos_;
    bool has_dot = false;
    while (has_more()) {
        const char ch = peek();
        if (std::isdigit(static_cast<unsigned char>(ch))) {
            advance();
        } else if (ch == '.' && !has_dot) {
            has_dot = true;
            advance();
        } else {
            break;
        }
    }
    const std::string text = input_.substr(start, pos_ - start);
    try {
        if (has_dot) {
            size_t parsed = 0;
            const double val = std::stod(text, &parsed);
            if (parsed != text.size()) throw std::invalid_argument("trailing");
            return Token::real(val);
        } else {
            size_t parsed = 0;
            const int64_t val = std::stoll(text, &parsed, 10);
            if (parsed != text.size()) throw std::invalid_argument("trailing");
            return Token::integer(val);
        }
    } catch (...) {
        throw DbError::syntax(std::string(has_dot ? "Invalid real: '" : "Invalid integer: '") + text + "'");
    }
}

Token Tokenizer::read_identifier_or_keyword() {
    const size_t start = pos_;
    while (has_more()) {
        const char ch = peek();
        if (std::isalnum(static_cast<unsigned char>(ch)) || ch == '_') {
            advance();
        } else {
            break;
        }
    }
    const std::string word = input_.substr(start, pos_ - start);
    const std::string upper = to_upper_ascii(word);

    if (upper == "SELECT") return Token::simple(TokenType::Select);
    if (upper == "FROM") return Token::simple(TokenType::From);
    if (upper == "WHERE") return Token::simple(TokenType::Where);
    if (upper == "INSERT") return Token::simple(TokenType::Insert);
    if (upper == "INTO") return Token::simple(TokenType::Into);
    if (upper == "VALUES") return Token::simple(TokenType::Values);
    if (upper == "UPDATE") return Token::simple(TokenType::Update);
    if (upper == "SET") return Token::simple(TokenType::Set);
    if (upper == "DELETE") return Token::simple(TokenType::Delete);
    if (upper == "CREATE") return Token::simple(TokenType::Create);
    if (upper == "TABLE") return Token::simple(TokenType::Table);
    if (upper == "PRIMARY") return Token::simple(TokenType::Primary);
    if (upper == "KEY") return Token::simple(TokenType::Key);
    if (upper == "NOT") return Token::simple(TokenType::Not);
    if (upper == "NULL") return Token::simple(TokenType::Null);
    if (upper == "AND") return Token::simple(TokenType::And);
    if (upper == "OR") return Token::simple(TokenType::Or);
    if (upper == "TRUE") return Token::simple(TokenType::True);
    if (upper == "FALSE") return Token::simple(TokenType::False);

    if (upper == "ORDER") return Token::simple(TokenType::Order);
    if (upper == "BY") return Token::simple(TokenType::By);
    if (upper == "LIMIT") return Token::simple(TokenType::Limit);
    if (upper == "OFFSET") return Token::simple(TokenType::Offset);
    if (upper == "ASC") return Token::simple(TokenType::Asc);
    if (upper == "DESC") return Token::simple(TokenType::Desc);
    if (upper == "DISTINCT") return Token::simple(TokenType::Distinct);

    if (upper == "AS") return Token::simple(TokenType::As);
    if (upper == "COUNT") return Token::simple(TokenType::Count);
    if (upper == "SUM") return Token::simple(TokenType::Sum);
    if (upper == "AVG") return Token::simple(TokenType::Avg);
    if (upper == "MIN") return Token::simple(TokenType::Min);
    if (upper == "MAX") return Token::simple(TokenType::Max);
    if (upper == "GROUP") return Token::simple(TokenType::Group);
    if (upper == "HAVING") return Token::simple(TokenType::Having);

    if (upper == "LIKE") return Token::simple(TokenType::Like);
    if (upper == "IS") return Token::simple(TokenType::Is);
    if (upper == "IN") return Token::simple(TokenType::In);
    if (upper == "BETWEEN") return Token::simple(TokenType::Between);

    if (upper == "DROP") return Token::simple(TokenType::Drop);
    if (upper == "ALTER") return Token::simple(TokenType::Alter);
    if (upper == "ADD") return Token::simple(TokenType::Add);
    if (upper == "COLUMN") return Token::simple(TokenType::Column);
    if (upper == "RENAME") return Token::simple(TokenType::Rename);
    if (upper == "TO") return Token::simple(TokenType::To);
    if (upper == "IF") return Token::simple(TokenType::If);
    if (upper == "EXISTS") return Token::simple(TokenType::Exists);
    if (upper == "AUTOINCREMENT") return Token::simple(TokenType::Autoincrement);

    if (upper == "BEGIN") return Token::simple(TokenType::Begin);
    if (upper == "COMMIT") return Token::simple(TokenType::Commit);
    if (upper == "ROLLBACK") return Token::simple(TokenType::Rollback);
    if (upper == "TRANSACTION") return Token::simple(TokenType::Transaction);

    return Token::ident(word);
}

}  // namespace minidb::sql
