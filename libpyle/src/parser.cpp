

#include "pyle/parser.hpp"
#include "pyle/ast.hpp"
#include "pyle/error_reporter.hpp"
#include "pyle/token.hpp"
#include <memory>
#include <utility>
#include <vector>
#include <fmt/format.h>

namespace pyle {

    static std::unique_ptr<Expr> clone_expr(Expr* e) {
        if (!e) return nullptr;
        if (auto* v = dynamic_cast<VariableExpr*>(e)) {
            return std::make_unique<VariableExpr>(v->name);
        }
        if (auto* l = dynamic_cast<LiteralExpr*>(e)) {
            return std::make_unique<LiteralExpr>(l->token);
        }
        if (auto* g = dynamic_cast<GetFieldExpr*>(e)) {
            auto obj = clone_expr(g->obj.get());
            if (!obj) return nullptr;
            return std::make_unique<GetFieldExpr>(std::move(obj), g->name);
        }
        if (auto* idx = dynamic_cast<IndexExpr*>(e)) {
            auto callee = clone_expr(idx->callee.get());
            if (!callee) return nullptr;
            auto index = clone_expr(idx->index.get());
            if (!index) return nullptr;
            return std::make_unique<IndexExpr>(std::move(callee), std::move(index), idx->bracket);
        }
        return nullptr;
    }

    std::vector<std::unique_ptr<Stmt>> Parser::parse() {
        std::vector<std::unique_ptr<Stmt>> stmts;
        try {
            while (!is_at_end()) {
                size_t before = current;
                stmts.push_back(statement());
                if (current == before && !is_at_end()) advance();
            }
        } catch (ParserError& error) {
        }
        return stmts;
    }

    Token Parser::advance() {
        if (!is_at_end()) current++;
        return previous();
    }

    bool Parser::check(const TokenType type) const {
        if (is_at_end()) return false;
        return peek().type == type;
    }

    bool Parser::match(std::initializer_list<TokenType> types) {
        for (const TokenType type: types) {
            if (check(type)) {
                advance();
                return true;
            }
        }
        return false;
    }

    Token Parser::consume(TokenType type, const std::string &message) {
        if (check(type)) return advance();

        reporter.report(peek().selection, ErrorType::Syntax, message, peek().lexeme.size());
        throw ParserError();
    }

    void Parser::consume_statement_end() {
        if (match({TokenType::SEMICOLON})) return;

        if (is_at_end()) return;

        if (check(TokenType::RIGHT_BRACE)) return;

        if (peek().selection.line > previous().selection.line) return;

        reporter.report(peek().selection, ErrorType::Syntax, "Expected newline or ';' after statement.", peek().lexeme.size());
        throw ParserError();
    }

    void Parser::synchronize() {
        if (previous().type == TokenType::SEMICOLON) return;

        while (!is_at_end()) {
            if (previous().type == TokenType::SEMICOLON) return;
            if (check(TokenType::RIGHT_BRACE)) return;

            switch (peek().type) {
                case TokenType::IF:
                case TokenType::FOR:
                case TokenType::WHILE:
                case TokenType::FN:
                case TokenType::LET:
                case TokenType::STRUCT:
                case TokenType::RETURN:
                    return;
                default:
                    break;
            }
            advance();
        }
    }

    std::unique_ptr<Stmt> Parser::statement() {
        size_t start = current;
        try {
            if (match({TokenType::LET})) return var_declaration();
            if (match({TokenType::LEFT_BRACE})) return block();
            if (match({TokenType::IF})) return if_statement();
            if (match({TokenType::WHILE})) return while_statement();
            if (match({TokenType::LOOP})) return loop_statement();
            if (match({TokenType::FOR})) return for_statement();
            if (match({TokenType::FN})) return function_declaration();
            if (match({TokenType::RETURN})) return return_statement();
            if (match({TokenType::BREAK})) return break_statement();
            if (match({TokenType::CONTINUE})) return continue_statement();
            if (match({TokenType::STRUCT})) return struct_declaration();
            if (match({TokenType::ENUM})) return enum_declaration();

            return expression_statement();
        } catch (ParserError& err) {
            synchronize();
            if (current == start && !check(TokenType::RIGHT_BRACE) && !is_at_end()) advance();
            return nullptr;
        }
    }

    std::string Parser::parse_type_name() {
        std::string out;
        if (match({TokenType::NONE})) {
            out = "none";
        } else {
            out = std::string(consume(TokenType::IDENTIFIER, "Expected type name.").lexeme);
            while (match({TokenType::LEFT_BRACKET})) {
                out += "[";
                if (!check(TokenType::RIGHT_BRACKET)) {
                    do {
                        out += parse_type_name();
                        if (!match({TokenType::COMMA})) break;
                        out += ",";
                    } while (true);
                }
                consume(TokenType::RIGHT_BRACKET, "Expected ']' to close this type.");
                out += "]";
            }
        }
        if (match({TokenType::QUESTION})) out += "?";
        while (match({TokenType::PIPE})) {
            out += " | ";
            out += parse_type_name();
        }
        return out;
    }

    std::vector<Token> Parser::parse_params() {
        Token open_paren = consume(TokenType::LEFT_PAREN, "Expected '(' for parameters.");
        std::vector<Token> params;
        if (!check(TokenType::RIGHT_PAREN)) {
            do {
                if (params.size() >= 255) {
                    reporter.report(peek().selection, ErrorType::Syntax, "Cannot have more than 255 parameters", peek().lexeme.size());
                    throw ParserError();
                }
                params.push_back(consume(TokenType::IDENTIFIER, "Expected parameter name."));
                if (match({TokenType::COLON})) {
                    parse_type_name();
                }
            } while (match({TokenType::COMMA}));
        }
        
        if (!check(TokenType::RIGHT_PAREN)) {
            reporter.report(open_paren.selection, ErrorType::Syntax, "Expected ')' to match this '(' parameters list.", open_paren.lexeme.size());
            throw ParserError();
        }
        consume(TokenType::RIGHT_PAREN, "Expected ')' after parameters.");
        return params;
    }

    std::unique_ptr<Stmt> Parser::function_declaration() {
        Token name = consume(TokenType::IDENTIFIER, "Expected function name.");
        std::vector<Token> params;
        std::vector<std::string> param_types;
        if (check(TokenType::LEFT_PAREN)) {
            consume(TokenType::LEFT_PAREN, "");
            if (!check(TokenType::RIGHT_PAREN)) {
                do {
                    params.push_back(consume(TokenType::IDENTIFIER, "Expected parameter name."));
                    if (match({TokenType::COLON})) {
                        param_types.push_back(parse_type_name());
                    } else {
                        param_types.push_back("");
                    }
                } while (match({TokenType::COMMA}));
            }
            consume(TokenType::RIGHT_PAREN, "Expected ')' after parameters.");
        }
        std::unique_ptr<BlockStmt> body;
        std::string return_type;

        if (match({TokenType::COLON})) {
            // return type annotation: fn name(params): RetType { body }
            return_type = parse_type_name();
            consume(TokenType::LEFT_BRACE, "Expected '{' before function body.");
            body = function_body();
        } else if (match({TokenType::ARROW})) {
            // expression-bodied function: fn name(params) => expr
            std::unique_ptr<Expr> expr = expression();
            consume_statement_end();

            std::vector<std::unique_ptr<Stmt>> statements;
            statements.push_back(std::make_unique<ReturnStmt>(std::move(expr)));
            body = std::make_unique<BlockStmt>(std::move(statements));
        } else {
            consume(TokenType::LEFT_BRACE, "Expected '{' before function body.");
            body = function_body();
        }
        
        return std::make_unique<FuncDeclStmt>(std::move(name), std::move(params), std::move(body), return_type, param_types);
    }

    std::unique_ptr<Stmt> Parser::struct_declaration() {
        Token name = consume(TokenType::IDENTIFIER, "Expected struct name.");
        std::vector<Token> fields;
        std::vector<std::string> field_types;
        if (match({TokenType::LEFT_PAREN})) {
            Token open_paren = previous();
            if (!check(TokenType::RIGHT_PAREN)) {
                do {
                    fields.push_back(consume(TokenType::IDENTIFIER, "Expected field name."));
                    if (match({TokenType::COLON})) {
                        field_types.push_back(parse_type_name());
                    } else {
                        field_types.push_back("");
                    }
                } while (match({TokenType::COMMA}));
            }
            
            if (!check(TokenType::RIGHT_PAREN)) {
                reporter.report(open_paren.selection, ErrorType::Syntax, "Expected ')' to close this fields list.", open_paren.lexeme.size());
                throw ParserError();
            }
            consume(TokenType::RIGHT_PAREN, "Expected ')' after struct fields.");
        }

        consume(TokenType::LEFT_BRACE, "Expected '{' before struct body.");
        std::vector<std::unique_ptr<FuncDeclStmt>> methods;
        while (!check(TokenType::RIGHT_BRACE) && !is_at_end()) {
            bool is_static = match({TokenType::STATIC}); 

            consume(TokenType::FN, "Expected 'fn' for method declaration inside struct.");
            Token method_name = consume(TokenType::IDENTIFIER, "Expected method name.");
            consume(TokenType::LEFT_PAREN, "Expected '(' after method name.");
            
            std::vector<Token> params;
            std::vector<std::string> method_param_types;
            Token self_tok(TokenType::IDENTIFIER, "self", method_name.selection);

            if (!is_static) {
                params.push_back(self_tok);
                method_param_types.push_back("");
            } else {
                if (method_name.lexeme == "_init") {
                    reporter.report(method_name.selection, ErrorType::Compile, 
                        "Constructor '_init' cannot be declared as a static method.");
                    throw ParserError();
                }
            }
            
            if (!check(TokenType::RIGHT_PAREN)) {
                do {
                    params.push_back(consume(TokenType::IDENTIFIER, "Expected parameter name."));
                    if (match({TokenType::COLON})) {
                        method_param_types.push_back(parse_type_name());
                    } else {
                        method_param_types.push_back("");
                    }
                } while (match({TokenType::COMMA}));
            }
            
            consume(TokenType::RIGHT_PAREN, "Expected ')' after parameters.");
            std::string method_return_type;
            if (match({TokenType::COLON})) {
                method_return_type = parse_type_name();
            }
            std::unique_ptr<BlockStmt> body;
            if (match({TokenType::ARROW})) {
                std::unique_ptr<Expr> expr = expression();
                consume_statement_end();

                std::vector<std::unique_ptr<Stmt>> statements;
                statements.push_back(std::make_unique<ReturnStmt>(std::move(expr)));
                body = std::make_unique<BlockStmt>(std::move(statements));
            } else {
                consume(TokenType::LEFT_BRACE, "Expected '{' before method body.");
                body = function_body();
            }
            
            if (!is_static && method_name.lexeme == "_init") {
                auto return_self = std::make_unique<ReturnStmt>(std::make_unique<VariableExpr>(self_tok));
                body->statements.push_back(std::move(return_self));
            }
            methods.push_back(std::make_unique<FuncDeclStmt>(method_name, std::move(params), std::move(body), method_return_type, method_param_types));
        }
        if (!check(TokenType::RIGHT_BRACE)) {
            reporter.report(peek().selection, ErrorType::Syntax, "Expected '}' after struct body.", peek().lexeme.size());
        } else {
            advance();
        }
        return std::make_unique<StructDeclStmt>(name, std::move(fields), std::move(methods), field_types);
    }

    std::unique_ptr<Stmt> Parser::enum_declaration() {
        Token name = consume(TokenType::IDENTIFIER, "Expected enum name.");
        consume(TokenType::LEFT_BRACE, "Expected '{' before enum body.");
        
        std::vector<std::pair<std::unique_ptr<Expr>, std::unique_ptr<Expr>>> entries;
        int64_t next_value = 0;
        bool has_valid_next_value = true; 
        
        if (!check(TokenType::RIGHT_BRACE)) {
            do {
                if (check(TokenType::RIGHT_BRACE)) break;
                
                Token member_name = consume(TokenType::IDENTIFIER, "Expected enum member name.");
                std::unique_ptr<Expr> key = std::make_unique<ImplicitStringExpr>(member_name);
                std::unique_ptr<Expr> value;
                
                if (match({TokenType::EQUAL})) {
                    value = expression();
                    has_valid_next_value = false;
                    
                    if (auto* lit = dynamic_cast<LiteralExpr*>(value.get())) {
                        if (lit->token.type == TokenType::INT) {
                            next_value = std::stoll(std::string(lit->token.lexeme)) + 1;
                            has_valid_next_value = true; 
                        }
                    }
                } else {
                    if (!has_valid_next_value) {
                        reporter.report(member_name.selection, ErrorType::Compile,
                            fmt::format("Enum member '{}' must have an explicit initializer because the preceding member is not an integer.", member_name.lexeme));
                        throw ParserError();
                    }
                    
                    std::string_view lex = save_string(std::to_string(next_value));
                    Token val_tok(TokenType::INT, lex, member_name.selection);
                    value = std::make_unique<LiteralExpr>(val_tok);
                    next_value++;
                }
                
                entries.push_back({std::move(key), std::move(value)});
                match({TokenType::COMMA});
            } while (!check(TokenType::RIGHT_BRACE) && !is_at_end());
        }
        
        consume(TokenType::RIGHT_BRACE, "Expected '}' after enum body.");
        
        auto map_expr = std::make_unique<MapExpr>(std::move(entries));
        return std::make_unique<VarDeclStmt>(name, std::move(map_expr));
    }

    std::unique_ptr<Stmt> Parser::return_statement() {
        Token keyword = previous();
        std::unique_ptr<Expr> value = nullptr;

        if (!check(TokenType::RIGHT_BRACE) && !check(TokenType::EOF_TOKEN) && 
            peek().selection.line == keyword.selection.line) {
            value = expression();
        }

        consume_statement_end();
        return std::make_unique<ReturnStmt>(std::move(value)); 
    }

    std::unique_ptr<Stmt> Parser::if_statement() {
        std::unique_ptr<Expr> condition = expression();

        std::unique_ptr<Stmt> then_branch = statement();
        std::unique_ptr<Stmt> else_branch = nullptr;

        if (match({TokenType::ELSE})) {
            else_branch = statement();
        } else if (match({TokenType::ELIF})){
            else_branch = if_statement();
        }

        return std::make_unique<IfStmt>(std::move(condition), std::move(then_branch), std::move(else_branch));
    }

    std::unique_ptr<Stmt> Parser::while_statement() {
        std::unique_ptr<Expr> condition = expression();
        std::unique_ptr<Stmt> body = statement();
        return std::make_unique<WhileStmt>(std::move(condition), std::move(body));
    }

    std::unique_ptr<Stmt> Parser::loop_statement() {
        Token true_token(TokenType::TRUE, "true", previous().selection);
        auto condition = std::make_unique<LiteralExpr>(true_token);
        
        std::unique_ptr<Stmt> body = statement();
        return std::make_unique<WhileStmt>(std::move(condition), std::move(body));
    }

    std::unique_ptr<Stmt> Parser::break_statement() {
        Token token = previous();
        consume_statement_end();
        return std::make_unique<BreakStmt>(token);
    }

    std::unique_ptr<Stmt> Parser::continue_statement() {
        Token token = previous();
        consume_statement_end();
        return std::make_unique<ContinueStmt>(token);
    }

    std::unique_ptr<Stmt> Parser::for_statement() {
        Token loop_var = consume(TokenType::IDENTIFIER, "Expected variable name after 'for'.");
        consume(TokenType::IN, "Expected 'in' after variable.");
        
        std::unique_ptr<Expr> iterable = expression();
        
        std::unique_ptr<Stmt> body = statement(); 
        
        return std::make_unique<ForStmt>(loop_var, std::move(iterable), std::move(body));
    }

    std::unique_ptr<Stmt> Parser::var_declaration() {
        Token name = consume(TokenType::IDENTIFIER, "Expected variable name.");
        std::string type_annotation;
        if (match({TokenType::COLON})) {
            type_annotation = parse_type_name();
        }

        std::unique_ptr<Expr> initializer = nullptr;
        if (match({TokenType::EQUAL})) {
            initializer = expression();
        }

        consume_statement_end();
        return std::make_unique<VarDeclStmt>(name, std::move(initializer), type_annotation);
    }

    std::unique_ptr<Stmt> Parser::expression_statement() {
        std::unique_ptr<Expr> expr = expression();
        consume_statement_end();
        return std::make_unique<ExpressionStmt>(std::move(expr));
    }

    std::unique_ptr<BlockStmt> Parser::block() {
        Token open_brace = previous();
        std::vector<std::unique_ptr<Stmt>> statements;
        while (!check(TokenType::RIGHT_BRACE) && !is_at_end()) {
            statements.push_back(statement());
        }
        
        if (!check(TokenType::RIGHT_BRACE)) {
            reporter.report(open_brace.selection, ErrorType::Syntax, "This '{' was never closed.", open_brace.lexeme.size());
            throw ParserError();
        }
        Token close_brace = consume(TokenType::RIGHT_BRACE, "Expected '}' after block.");
        auto blk = std::make_unique<BlockStmt>(std::move(statements));
        blk->close_line = (int)close_brace.selection.line;
        return blk;
    }

    std::unique_ptr<BlockStmt> Parser::function_body() {
        try {
            return block();
        } catch (const ParserError&) {
            return std::make_unique<BlockStmt>(std::vector<std::unique_ptr<Stmt>>{});
        }
    }


    std::unique_ptr<Expr> Parser::expression() {
        return assignment();
    }

    std::unique_ptr<Expr> Parser::assignment() {
        std::unique_ptr<Expr> expr = logical_or();

        if (match({TokenType::EQUAL})) {
            Token equals = previous();

            std::unique_ptr<Expr> value = assignment();

            if (auto* var_expr = dynamic_cast<VariableExpr*>(expr.get())) {
                Token name = var_expr->name;
                return std::make_unique<AssignExpr>(name, std::move(value));
            }
            if (auto* get_field = dynamic_cast<GetFieldExpr*>(expr.get())) {
                return std::make_unique<SetFieldExpr>(std::move(get_field->obj), get_field->name, std::move(value));
            }
            if (auto* index_expr = dynamic_cast<IndexExpr*>(expr.get())) {
                 return std::make_unique<IndexAssignExpr>(
                    std::move(index_expr->callee),
                    std::move(index_expr->index),
                    std::move(value),
                    index_expr->bracket 
                );
            }

            reporter.report(equals.selection, ErrorType::Syntax, "Invalid assignment target.");
        }

        if (match({TokenType::COLON})) {
            Token colon = previous();
            std::string annotation = parse_type_name();
            if (!match({TokenType::EQUAL})) {
                reporter.report(colon.selection, ErrorType::Syntax, "Expected '=' after type annotation.");
                throw ParserError();
            }
            std::unique_ptr<Expr> value = assignment();
            if (auto* get_field = dynamic_cast<GetFieldExpr*>(expr.get())) {
                return std::make_unique<SetFieldExpr>(std::move(get_field->obj), get_field->name, std::move(value), std::move(annotation));
            }
            reporter.report(colon.selection, ErrorType::Syntax, "Invalid typed assignment target.");
            throw ParserError();
        }

        if (match({TokenType::PLUS_EQUAL, TokenType::MINUS_EQUAL, TokenType::STAR_EQUAL, TokenType::SLASH_EQUAL,
                   TokenType::AMP_EQUAL, TokenType::PIPE_EQUAL, TokenType::CARET_EQUAL,
                   TokenType::LESS_LESS_EQUAL, TokenType::GREATER_GREATER_EQUAL})) {
            Token op_eq = previous();
            std::unique_ptr<Expr> value = assignment();
            
            TokenType binary_op_type;
            std::string_view op_lexeme;
            if (op_eq.type == TokenType::PLUS_EQUAL) { binary_op_type = TokenType::PLUS; op_lexeme = "+"; }
            else if (op_eq.type == TokenType::MINUS_EQUAL) { binary_op_type = TokenType::MINUS; op_lexeme = "-"; }
            else if (op_eq.type == TokenType::STAR_EQUAL) { binary_op_type = TokenType::STAR; op_lexeme = "*"; }
            else if (op_eq.type == TokenType::SLASH_EQUAL) { binary_op_type = TokenType::SLASH; op_lexeme = "/"; }
            else if (op_eq.type == TokenType::AMP_EQUAL) { binary_op_type = TokenType::AMP; op_lexeme = "&"; }
            else if (op_eq.type == TokenType::PIPE_EQUAL) { binary_op_type = TokenType::PIPE; op_lexeme = "|"; }
            else if (op_eq.type == TokenType::CARET_EQUAL) { binary_op_type = TokenType::CARET; op_lexeme = "^"; }
            else if (op_eq.type == TokenType::LESS_LESS_EQUAL) { binary_op_type = TokenType::LESS_LESS; op_lexeme = "<<"; }
            else { binary_op_type = TokenType::GREATER_GREATER; op_lexeme = ">>"; }
                
            Token binary_op(binary_op_type, op_lexeme, op_eq.selection);
            
            auto left_clone = clone_expr(expr.get());
            if (!left_clone) {
                reporter.report(op_eq.selection, ErrorType::Syntax, "Invalid compound assignment target.");
                throw ParserError();
            }
            
            auto binary_expr = std::make_unique<BinaryExpr>(std::move(left_clone), binary_op, std::move(value));
            
            if (auto* var_expr = dynamic_cast<VariableExpr*>(expr.get())) {
                return std::make_unique<AssignExpr>(var_expr->name, std::move(binary_expr));
            }
            if (auto* get_field = dynamic_cast<GetFieldExpr*>(expr.get())) {
                return std::make_unique<SetFieldExpr>(std::move(get_field->obj), get_field->name, std::move(binary_expr));
            }
            if (auto* index_expr = dynamic_cast<IndexExpr*>(expr.get())) {
                return std::make_unique<IndexAssignExpr>(
                    std::move(index_expr->callee), 
                    std::move(index_expr->index), 
                    std::move(binary_expr),
                    index_expr->bracket
                );
            }
            
            reporter.report(op_eq.selection, ErrorType::Syntax, "Invalid compound assignment target.");
            throw ParserError();
    }
    

        return expr;
    }

    std::unique_ptr<Expr> Parser::logical_or() {
        std::unique_ptr<Expr> expr = logical_and();

        while (match({TokenType::OR})) {
            Token op = previous();
            std::unique_ptr<Expr> right = logical_and();
            expr = std::make_unique<LogicalExpr>(std::move(expr), op, std::move(right));
        }

        return expr;
    }

    std::unique_ptr<Expr> Parser::logical_and() {
        std::unique_ptr<Expr> expr = equality();

        while (match({TokenType::AND})) {
            Token op = previous();
            std::unique_ptr<Expr> right = equality();
            expr = std::make_unique<LogicalExpr>(std::move(expr), op, std::move(right));
        }

        return expr;
    }

    std::unique_ptr<Expr> Parser::equality() {
        std::unique_ptr<Expr> expr = comparison();

        while (match({TokenType::BANG_EQUAL, TokenType::EQUAL_EQUAL})) {
            Token op = previous();
            std::unique_ptr<Expr> right = comparison();
            expr = std::make_unique<BinaryExpr>(std::move(expr), op, std::move(right));
        }

        return expr;
    }

    std::unique_ptr<Expr> Parser::comparison() {
        std::unique_ptr<Expr> expr = range();

        while (match({TokenType::GREATER, TokenType::GREATER_EQUAL, TokenType::LESS, TokenType::LESS_EQUAL})) {
            Token op = previous();
            std::unique_ptr<Expr> right = range();
            expr = std::make_unique<BinaryExpr>(std::move(expr), op, std::move(right));
        }

        return expr;
    }

    std::unique_ptr<Expr> Parser::range() {
        std::unique_ptr<Expr> expr = bit_or();
        if (match({TokenType::DOT_DOT})) {
            Token op = previous();
            std::unique_ptr<Expr> right = bit_or();
            expr = std::make_unique<BinaryExpr>(std::move(expr), op, std::move(right));
        }
        return expr;
    }

    std::unique_ptr<Expr> Parser::bit_or() {
        std::unique_ptr<Expr> expr = bit_xor();

        while (match({TokenType::PIPE})) {
            Token op = previous();
            std::unique_ptr<Expr> right = bit_xor();
            expr = std::make_unique<BinaryExpr>(std::move(expr), op, std::move(right));
        }

        return expr;
    }

    std::unique_ptr<Expr> Parser::bit_xor() {
        std::unique_ptr<Expr> expr = bit_and();

        while (match({TokenType::CARET})) {
            Token op = previous();
            std::unique_ptr<Expr> right = bit_and();
            expr = std::make_unique<BinaryExpr>(std::move(expr), op, std::move(right));
        }

        return expr;
    }

    std::unique_ptr<Expr> Parser::bit_and() {
        std::unique_ptr<Expr> expr = shift();

        while (match({TokenType::AMP})) {
            Token op = previous();
            std::unique_ptr<Expr> right = shift();
            expr = std::make_unique<BinaryExpr>(std::move(expr), op, std::move(right));
        }

        return expr;
    }

    std::unique_ptr<Expr> Parser::shift() {
        std::unique_ptr<Expr> expr = term();

        while (match({TokenType::LESS_LESS, TokenType::GREATER_GREATER})) {
            Token op = previous();
            std::unique_ptr<Expr> right = term();
            expr = std::make_unique<BinaryExpr>(std::move(expr), op, std::move(right));
        }

        return expr;
    }

    std::unique_ptr<Expr> Parser::term() {
        std::unique_ptr<Expr> expr = factor();
        while (match({TokenType::PLUS, TokenType::MINUS})) {
            Token op = previous();
            std::unique_ptr<Expr> right = factor();


            expr = std::make_unique<BinaryExpr>(std::move(expr), op, std::move(right));
        }

        return expr;
    }

    std::unique_ptr<Expr> Parser::factor() {
        std::unique_ptr<Expr> expr = unary();

        while (match({TokenType::STAR, TokenType::SLASH, TokenType::PERCENT})) {
            Token op = previous();
            std::unique_ptr<Expr> right = unary();

            expr = std::make_unique<BinaryExpr>(std::move(expr), op, std::move(right));
        }

        return expr;
    }

    std::unique_ptr<Expr> Parser::unary() {
        if (match({TokenType::NOT, TokenType::MINUS, TokenType::PLUS, TokenType::TILDE})) {
            Token op = previous();
            std::unique_ptr<Expr> right = unary();
            return std::make_unique<UnaryExpr>(op, std::move(right));
        }

        return call();
    }

    std::unique_ptr<Expr> Parser::call() {
        std::unique_ptr<Expr> expr = primary();
        while (true) {
            if (match({TokenType::LEFT_PAREN})) {
                expr = finish_call(std::move(expr), previous());
            } else if (match({TokenType::DOT})) {
                Token field_name = consume(TokenType::IDENTIFIER, "Expected field or method name.");
                if (match({TokenType::LEFT_PAREN})) {
                    Token open_paren = previous();
                    
                    if (check(TokenType::IDENTIFIER) && peek_next() == TokenType::COLON) {
                        auto get_field = std::make_unique<GetFieldExpr>(std::move(expr), field_name);
                        
                        std::vector<std::pair<Token, std::unique_ptr<Expr>>> kwargs;
                        do {
                            Token key = consume(TokenType::IDENTIFIER, "Expected field name.");
                            consume(TokenType::COLON, "Expected ':' after field name.");
                            kwargs.push_back({key, expression()});
                        } while (match({TokenType::COMMA}));
                        
                        if (!check(TokenType::RIGHT_PAREN)) {
                            reporter.report(open_paren.selection, ErrorType::Syntax, "This '(' was never closed.", open_paren.lexeme.size());
                            throw ParserError();
                        }
                        Token paren = consume(TokenType::RIGHT_PAREN, "Expected ')' after arguments.");
                        expr = std::make_unique<CallKwExpr>(std::move(get_field), paren, std::move(kwargs));
                    } else {
                        std::vector<std::unique_ptr<Expr>> arguments;
                        if (!check(TokenType::RIGHT_PAREN)) {
                            do {
                                arguments.push_back(expression());
                            } while (match({TokenType::COMMA}));
                        }
                        Token paren = consume(TokenType::RIGHT_PAREN, "Expected ')' after arguments.");
                        expr = std::make_unique<MethodCallExpr>(std::move(expr), field_name, paren, std::move(arguments));
                    }
                } else {
                    expr = std::make_unique<GetFieldExpr>(std::move(expr), field_name);
                }
            } else if(match({TokenType::LEFT_BRACKET})) {
                Token bracket = previous();
                std::unique_ptr<Expr> index = expression();
                consume(TokenType::RIGHT_BRACKET, "Expected ']' after index.");
                expr = std::make_unique<IndexExpr>(std::move(expr), std::move(index), bracket);
            } else {
                break;
            }
        }
        return expr;
    }

     std::unique_ptr<Expr> Parser::finish_call(std::unique_ptr<Expr> callee, Token open_paren) {
        std::vector<std::unique_ptr<Expr>> arguments;
        if (check(TokenType::IDENTIFIER) && peek_next() == TokenType::COLON) {
            std::vector<std::pair<Token, std::unique_ptr<Expr>>> kwargs;
            do {
                Token key = consume(TokenType::IDENTIFIER, "Expected field name.");
                consume(TokenType::COLON, "Expected ':' after field name.");
                kwargs.push_back({key, expression()});
            } while (match({TokenType::COMMA}));
            
            if (!check(TokenType::RIGHT_PAREN)) {
                reporter.report(open_paren.selection, ErrorType::Syntax, "This '(' was never closed.", open_paren.lexeme.size());
                throw ParserError();
            }
            Token paren = consume(TokenType::RIGHT_PAREN, "Expected ')' after arguments.");
            return std::make_unique<CallKwExpr>(std::move(callee), paren, std::move(kwargs));
        }
        if (!check(TokenType::RIGHT_PAREN)) {
            do {
                if (arguments.size() >= 255) {
                    reporter.report(peek().selection, ErrorType::Syntax, "Cannot have more than 255 arguments.", peek().lexeme.size());
                    throw ParserError();
                }
                arguments.push_back(expression());
            } while (match({TokenType::COMMA}));
        }
        
        if (!check(TokenType::RIGHT_PAREN)) {
            reporter.report(open_paren.selection, ErrorType::Syntax, "This '(' was never closed.", open_paren.lexeme.size());
            throw ParserError();
        }
        Token paren = consume(TokenType::RIGHT_PAREN, "Expected ')' after arguments.");
        return std::make_unique<CallExpr>(std::move(callee), paren, std::move(arguments));
    }
    
    std::unique_ptr<Expr> Parser::func_expression() {
        std::vector<Token> params = parse_params();
        std::unique_ptr<BlockStmt> body;

        if (match({TokenType::ARROW})) {
            auto expr = expression();
            std::vector<std::unique_ptr<Stmt>> statements;
            statements.push_back(std::make_unique<ReturnStmt>(std::move(expr)));
            body = std::make_unique<BlockStmt>(std::move(statements));
        } else {
            consume(TokenType::LEFT_BRACE, "Expected '{' before function body.");
            body = block();
        }
        
        return std::make_unique<FuncExpr>(std::move(params), std::move(body));
    }

    std::unique_ptr<Expr> Parser::primary() {
        if (match({TokenType::INT, TokenType::FLOAT, TokenType::STRING, 
                TokenType::TRUE, TokenType::FALSE, TokenType::NONE})) {
            Token tok = previous();
            auto lit = std::make_unique<LiteralExpr>(tok);
            if (tok.type == TokenType::STRING) lit->resolved_type = "string";
            else if (tok.type == TokenType::INT) lit->resolved_type = "int";
            else if (tok.type == TokenType::FLOAT) lit->resolved_type = "float";
            else if (tok.type == TokenType::TRUE || tok.type == TokenType::FALSE) lit->resolved_type = "bool";
            else if (tok.type == TokenType::NONE) lit->resolved_type = "none";
            return lit;
        }

        if (match({TokenType::FN})) { 
            return func_expression();
        }

        if (match({TokenType::IDENTIFIER})) {
            return std::make_unique<VariableExpr>(previous());
        }

        if (match({TokenType::LEFT_PAREN})) {
            Token open_paren = previous();

            if (check(TokenType::RIGHT_PAREN)) {
                consume(TokenType::RIGHT_PAREN, "Expected ')' after '('.");
                return std::make_unique<TupleExpr>(std::vector<std::unique_ptr<Expr>>{});
            }

            std::unique_ptr<Expr> expr = expression();

            if (match({TokenType::COMMA})) {
                std::vector<std::unique_ptr<Expr>> elements;
                elements.push_back(std::move(expr));
                if (!check(TokenType::RIGHT_PAREN)) {
                    do {
                        elements.push_back(expression());
                    } while (match({TokenType::COMMA}));
                }

                if (!check(TokenType::RIGHT_PAREN)) {
                    reporter.report(open_paren.selection, ErrorType::Syntax, "This '(' was never closed.", open_paren.lexeme.size());
                    throw ParserError();
                }
                consume(TokenType::RIGHT_PAREN, "Expected ')' after tuple elements.");
                return std::make_unique<TupleExpr>(std::move(elements));
            }

            if (!check(TokenType::RIGHT_PAREN)) {
                reporter.report(open_paren.selection, ErrorType::Syntax, "This '(' was never closed.", open_paren.lexeme.size());
                throw ParserError();
            }

            consume(TokenType::RIGHT_PAREN, "Expected ')' after expression");
            return std::make_unique<GroupingExpr>(std::move(expr));
        }

        if (match({TokenType::LEFT_BRACKET})) {
            Token open_bracket = previous();
            std::vector<std::unique_ptr<Expr>> elements;
            if (!check(TokenType::RIGHT_BRACKET)) {
                do {
                    if (check(TokenType::RIGHT_BRACKET)) break; 
                    elements.push_back(expression());
                } while (match({TokenType::COMMA}));
            }
            
            if (!check(TokenType::RIGHT_BRACKET)) {
                reporter.report(open_bracket.selection, ErrorType::Syntax, "This '[' was never closed.", open_bracket.lexeme.size());
                throw ParserError();
            }
            consume(TokenType::RIGHT_BRACKET, "Expected ']' after array elements.");
            auto arr = std::make_unique<ArrayExpr>(std::move(elements));
            arr->resolved_type = "array";
            return arr;
        }

        if (match({TokenType::LEFT_BRACE})) {
            Token open_brace = previous();
            std::vector<std::pair<std::unique_ptr<Expr>, std::unique_ptr<Expr>>> entries;
           
            if (!check(TokenType::RIGHT_BRACE)) {
                do {
                    if (check(TokenType::RIGHT_BRACE)) break;
                    std::unique_ptr<Expr> key;
                    if (match({TokenType::IDENTIFIER})) {
                        key = std::make_unique<ImplicitStringExpr>(previous());
                    } else {
                        key = logical_or();
                    }
                    consume(TokenType::COLON, "Expected ':' after map key.");
                    std::unique_ptr<Expr> value = expression();
                    entries.push_back({std::move(key), std::move(value)});
                } while (match({TokenType::COMMA}));
            }
            
            if (!check(TokenType::RIGHT_BRACE)) {
                reporter.report(open_brace.selection, ErrorType::Syntax, "This '{' was never closed.", open_brace.lexeme.size());
                throw ParserError();
            }
            consume(TokenType::RIGHT_BRACE, "Expected '}' after map entries.");
            auto map_expr = std::make_unique<MapExpr>(std::move(entries));
            map_expr->resolved_type = "map";
            return map_expr;
        }

        if (match({TokenType::YIELD})) {
            Token yield_token = previous();
            std::unique_ptr<Expr> value = nullptr;
            // Parse optional value expression if not followed immediately by statements endings
            if (!check(TokenType::RIGHT_PAREN) && !check(TokenType::RIGHT_BRACE) &&
                !check(TokenType::RIGHT_BRACKET) && !check(TokenType::COMMA) &&
                !check(TokenType::SEMICOLON) && !check(TokenType::EOF_TOKEN) &&
                peek().selection.line == yield_token.selection.line) {
                value = expression();
            }
            return std::make_unique<YieldExpr>(yield_token, std::move(value));
        }

        reporter.report(peek().selection, ErrorType::Syntax, "Expected expression", peek().lexeme.size());
        throw ParserError();
    }


}

