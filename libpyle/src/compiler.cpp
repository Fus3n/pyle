#include "pyle/compiler.hpp"

#include "pyle/ast.hpp"
#include "pyle/bytecode.hpp"
#include "pyle/token.hpp"
#include "pyle/value.hpp"
#include "pyle/vm.hpp"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>


namespace pyle {
    std::string Compiler::process_str_escapes(const Token& token) {
        std::string_view str = token.lexeme.substr(1, token.lexeme.size() - 2);
        std::string result;
        result.reserve(str.size());
        
        for (size_t i = 0; i < str.size(); ++i) {
            char c = str[i];
            if (c == '\\') {
                if (i + 1 < str.size()) {
                    char next = str[i + 1];
                    switch (next) {
                        case 'n':  result += '\n'; break;
                        case 'e':  result += '\x1b'; break; 
                        case 't':  result += '\t'; break;
                        case 'r':  result += '\r'; break;
                        case '\\': result += '\\'; break;
                        case '"':  result += '"';  break;
                        case '\'': result += '\''; break;
                        case '0':  result += '\0'; break;
                        default: 
                            reporter.report(token.selection, ErrorType::Compile, 
                                fmt::format("Invalid string escape sequence: '\\{}'", next));
                            return ""; 
                    }
                    i++; 
                } else {
                    reporter.report(token.selection, ErrorType::Compile, "String cannot end with a raw backslash.");
                    return "";
                }
            } else {
                result += c;
            }
        }
        return result;
    }

    void Compiler::emit_instruction(OpCode op, uint32_t operand, size_t line) {
        current_chunk->instr.push_back(encode(op, operand));
        current_chunk->lines.push_back(line);
    }

    size_t Compiler::emit_jump(OpCode op, size_t line) {
        emit_instruction(op, 0xFFFF, line);
        return current_chunk->instr.size() - 1;
    }

    void Compiler::patch_jump(size_t offset) {
        size_t jump = current_chunk->instr.size() - 1 - offset;

        OpCode op = get_op(current_chunk->instr[offset]);
        current_chunk->instr[offset] = encode(op, static_cast<uint32_t>(jump));
    }

    void Compiler::patch_jump_to(size_t offset, size_t target) {
        OpCode op = get_op(current_chunk->instr[offset]);
        current_chunk->instr[offset] = encode(op, static_cast<uint32_t>(target - offset - 1));
    }

    void Compiler::emit_loop(size_t loop_start, size_t line) {
        size_t jump = current_chunk->instr.size() - loop_start + 1;
        emit_instruction(OpCode::LOOP, static_cast<uint32_t>(jump), line);
    }

    uint64_t Compiler::value_bits(const Value& value) const {
        uint64_t bits = 0;
        static_assert(sizeof(bits) == sizeof(value.as_int), "Unsupported Value payload size");
        std::memcpy(&bits, &value.as_int, sizeof(bits));
        return bits;
    }

    uint32_t Compiler::make_constant(Value value) {
        const ConstPoolKey key{static_cast<uint8_t>(value.tag), value_bits(value)};
        auto it = const_lookup.find(key);
        if (it != const_lookup.end()) {
            return it->second;
        }

        current_chunk->const_pool.push_back(value);
        const uint32_t idx = static_cast<uint32_t>(current_chunk->const_pool.size() - 1);
        const_lookup.emplace(key, idx);
        return idx;
    }

    void Compiler::begin_scope() {
        current_state->scope_depth++;
    }


    void Compiler::end_scope() {
        current_state->scope_depth--;
        size_t popped = 0;
        while (!current_state->locals.empty() && current_state->locals.back().depth > current_state->scope_depth) {
            current_state->locals.pop_back();
            popped++;
        }
        if (popped > 0) {
            emit_instruction(OpCode::CLOSE_UPVALUES, static_cast<uint32_t>(current_state->locals.size()), 0);
            for (size_t i = 0; i < popped; ++i) {
                emit_instruction(OpCode::POP, 0, 0);
            }
        }
    }

    int Compiler::resolve_local(const Token &name) const {
        for (int i = static_cast<int>(current_state->locals.size()) - 1; i >= 0; i--) {
            if (current_state->locals[i].name.lexeme == name.lexeme) {
                return i;
            }
        }
        return -1;
    }

    int Compiler::resolve_global_slot(const Token& name) {
        HeapIdx name_idx = vm.intern_string(name.lexeme);
        auto it = vm.global_slot_map.find(name_idx);
        if (it == vm.global_slot_map.end()) {
            reporter.report(name.selection, ErrorType::Compile,
                            fmt::format("Undefined global '{}'.", name.lexeme));
            return -1;
        }
        return it->second;
    }

    int Compiler::resolve_local_in_state(CompileState* state, const Token& name) {
        for (int i = static_cast<int>(state->locals.size()) - 1; i >= 0; i--) {
            if (state->locals[i].name.lexeme == name.lexeme) {
                return i;
            }
        }
        return -1;
    }

    int Compiler::resolve_upvalue(CompileState* state, const Token& name) {
        if (state->enclosing == nullptr) return -1; 

        int local = resolve_local_in_state(state->enclosing, name);
        if (local != -1) {
            return add_upvalue(state, static_cast<uint8_t>(local), true);
        }

        int upvalue = resolve_upvalue(state->enclosing, name);
        if (upvalue != -1) {
            return add_upvalue(state, static_cast<uint8_t>(upvalue), false);
        }

        return -1; 
    }

    int Compiler::add_upvalue(CompileState* state, uint8_t index, bool is_local) {
        for (size_t i = 0; i < state->upvalues.size(); ++i) {
            if (state->upvalues[i].index == index && state->upvalues[i].is_local == is_local) {
                return static_cast<int>(i);
            }
        }

        state->upvalues.push_back({index, is_local});
        return static_cast<int>(state->upvalues.size() - 1);
    }


    HeapIdx Compiler::compile_function(const std::vector<Token>& params, BlockStmt* body, std::string_view name) {
        Function fn;
        fn.name = name;
        fn.arity = params.size();
        fn.source_file = reporter.get_script_name();
        
        Chunk* enclosing_chunk = current_chunk;
        int enclosing_scope = current_state->scope_depth;
        decltype(const_lookup) enclosing_lookup(std::move(const_lookup));

        // Push the nested compiler state
        CompileState state;
        state.enclosing = current_state;
        state.is_init = (name == "_init");
        current_state = &state;

        current_chunk = &fn.chunk;
        current_state->scope_depth = 0;

        begin_scope();
        for (const auto& param : params) {
            current_state->locals.push_back(Local{param, current_state->scope_depth});
        }

        for (const auto& s : body->statements) {
            if (!s) continue;
            s->accept(this);
            if (dynamic_cast<ReturnStmt*>(s.get()) != nullptr) break;
        }

        uint32_t none_idx = make_constant(Value());
        emit_instruction(OpCode::LOAD_CONST, none_idx, 0);
        emit_instruction(OpCode::RETURN, 0, 0);

        end_scope();

        fn.chunk.instr.push_back(encode(OpCode::Invalid, 0));
        fn.chunk.lines.push_back(0);

        for (const auto& uv : current_state->upvalues) {
            fn.upvalues.push_back(Function::UpvalueInfo{uv.index, uv.is_local});
        }

        fn.chunk.field_ic.resize(fn.chunk.instr.size());

        // Restore parent state
        const_lookup = std::move(enclosing_lookup);
        current_chunk = enclosing_chunk;
        current_state = state.enclosing;
        current_state->scope_depth = enclosing_scope;
        
        return vm.alloc(Object(std::move(fn)));
    }


    Chunk Compiler::compile(const std::vector<std::unique_ptr<Stmt>>& statements) {
        Chunk main_chunk;
        current_chunk = &main_chunk;

        CompileState state;
        current_state = &state;

        vm.set_gc_enabled(false);
        for (const auto& stmt : statements) {
            if (stmt) {
                stmt->accept(this);
            }
        }
        emit_instruction(OpCode::HALT, 0, 0);
        main_chunk.instr.push_back(encode(OpCode::Invalid, 0));
        main_chunk.lines.push_back(0);
        main_chunk.field_ic.resize(main_chunk.instr.size());
        vm.set_gc_enabled(true);
        return std::move(main_chunk);
    }

    void Compiler::visit_literal(LiteralExpr *expr) {
        Value v;
        Token tok = expr->token;

        if (tok.type == TokenType::INT) {
            v.tag = Value::Tag::Int;
            std::string lex_str(tok.lexeme);
            v.as_int = std::stoll(lex_str, nullptr, 0); 
        } else if (tok.type == TokenType::FLOAT) {
            v.tag = Value::Tag::Float;
            v.as_float = std::stod(std::string(tok.lexeme));
        } else if (tok.type == TokenType::STRING) {
            std::string processed = process_str_escapes(tok);
            HeapIdx idx = vm.intern_string(processed);
            v.tag = Value::Tag::StringRef;
            v.as_ref = idx;
        } else if (tok.type == TokenType::TRUE) {
            v = Value(true);
        } else if (tok.type == TokenType::FALSE) {
            v = Value(false);
        } else if (tok.type == TokenType::NONE) {
            v = Value();
        }

        uint32_t const_idx = make_constant(v);
        emit_instruction(OpCode::LOAD_CONST, const_idx, 1);
    }

    void Compiler::visit_grouping(GroupingExpr *expr) {
        expr->expression->accept(this);
    }

    bool Compiler::instruction_is_load_const(size_t offset, uint32_t& const_idx) const {
        if (offset >= current_chunk->instr.size()) return false;
        const uint32_t instr = current_chunk->instr[offset];
        if (get_op(instr) != OpCode::LOAD_CONST) return false;
        const_idx = get_operand(instr);
        return true;
    }

    void Compiler::pop_instructions(size_t count) {
        current_chunk->instr.resize(current_chunk->instr.size() - count);
        current_chunk->lines.resize(current_chunk->lines.size() - count);
    }

    bool Compiler::fold_arithmetic(TokenType op, const Value& lhs, const Value& rhs, Value& out) {
        const bool lhs_num = lhs.tag == Value::Tag::Int || lhs.tag == Value::Tag::Float;
        const bool rhs_num = rhs.tag == Value::Tag::Int || rhs.tag == Value::Tag::Float;

        if (lhs_num && rhs_num) {
            if (op == TokenType::SLASH || op == TokenType::PERCENT) {
                const bool zero_divisor = (rhs.tag == Value::Tag::Int && rhs.as_int == 0) ||
                    (rhs.tag == Value::Tag::Float && rhs.as_float == 0.0);
                if (zero_divisor) return false;
            }

            if (lhs.tag == Value::Tag::Int && rhs.tag == Value::Tag::Int) {
                switch (op) {
                    case TokenType::PLUS:    out = Value(lhs.as_int + rhs.as_int); break;
                    case TokenType::MINUS:   out = Value(lhs.as_int - rhs.as_int); break;
                    case TokenType::STAR:    out = Value(lhs.as_int * rhs.as_int); break;
                    case TokenType::SLASH:   out = Value(lhs.as_int / rhs.as_int); break;
                    case TokenType::PERCENT: out = Value(lhs.as_int % rhs.as_int); break;
                    default: return false;
                }
                return true;
            }

            const double da = (lhs.tag == Value::Tag::Int) ? static_cast<double>(lhs.as_int) : lhs.as_float;
            const double db = (rhs.tag == Value::Tag::Int) ? static_cast<double>(rhs.as_int) : rhs.as_float;
            switch (op) {
                case TokenType::PLUS:    out = Value(da + db); break;
                case TokenType::MINUS:   out = Value(da - db); break;
                case TokenType::STAR:    out = Value(da * db); break;
                case TokenType::SLASH:   out = Value(da / db); break;
                case TokenType::PERCENT: out = Value(std::fmod(da, db)); break;
                default: return false;
            }
            return true;
        }

        if (op == TokenType::PLUS &&
            lhs.tag == Value::Tag::StringRef && rhs.tag == Value::Tag::StringRef) {
            const std::string& sa = std::get<std::string>(vm.get_heap_object(lhs.as_ref).data);
            const std::string& sb = std::get<std::string>(vm.get_heap_object(rhs.as_ref).data);
            const HeapIdx idx = vm.intern_string(sa + sb);
            out = Value(Value::Tag::StringRef, idx);
            return true;
        }

        return false;
    }

    bool Compiler::fold_comparison(TokenType op, const Value& lhs, const Value& rhs, Value& out) {
        const bool lhs_num = lhs.tag == Value::Tag::Int || lhs.tag == Value::Tag::Float;
        const bool rhs_num = rhs.tag == Value::Tag::Int || rhs.tag == Value::Tag::Float;
        if (!lhs_num || !rhs_num) return false;

        bool result = false;
        if (lhs.tag == Value::Tag::Int && rhs.tag == Value::Tag::Int) {
            switch (op) {
                case TokenType::LESS:          result = lhs.as_int < rhs.as_int; break;
                case TokenType::LESS_EQUAL:    result = lhs.as_int <= rhs.as_int; break;
                case TokenType::GREATER:       result = lhs.as_int > rhs.as_int; break;
                case TokenType::GREATER_EQUAL: result = lhs.as_int >= rhs.as_int; break;
                default: return false;
            }
        } else {
            const double da = (lhs.tag == Value::Tag::Int) ? static_cast<double>(lhs.as_int) : lhs.as_float;
            const double db = (rhs.tag == Value::Tag::Int) ? static_cast<double>(rhs.as_int) : rhs.as_float;
            switch (op) {
                case TokenType::LESS:          result = da < db; break;
                case TokenType::LESS_EQUAL:    result = da <= db; break;
                case TokenType::GREATER:       result = da > db; break;
                case TokenType::GREATER_EQUAL: result = da >= db; break;
                default: return false;
            }
        }

        out = Value(result);
        return true;
    }

    bool Compiler::fold_bitwise(TokenType op, const Value& lhs, const Value& rhs, Value& out) {
        if (lhs.tag != Value::Tag::Int || rhs.tag != Value::Tag::Int) return false;

        const uint64_t a = static_cast<uint64_t>(lhs.as_int);
        const uint64_t b = static_cast<uint64_t>(rhs.as_int);
        switch (op) {
            case TokenType::AMP:   out = Value(static_cast<int64_t>(a & b)); return true;
            case TokenType::PIPE:  out = Value(static_cast<int64_t>(a | b)); return true;
            case TokenType::CARET: out = Value(static_cast<int64_t>(a ^ b)); return true;
            case TokenType::LESS_LESS:
                if (rhs.as_int < 0) return false;
                if (rhs.as_int >= 64) { out = Value(int64_t{0}); return true; }
                out = Value(static_cast<int64_t>(a << b));
                return true;
            case TokenType::GREATER_GREATER:
                if (rhs.as_int < 0) return false;
                if (rhs.as_int >= 64) { out = Value(lhs.as_int < 0 ? int64_t{-1} : int64_t{0}); return true; }
                out = Value(lhs.as_int >> static_cast<int>(rhs.as_int));
                return true;
            default:
                return false;
        }
    }

    bool Compiler::try_fold_binary(BinaryExpr* expr, uint32_t lhs_idx, uint32_t rhs_idx) {
        const Value& lhs = current_chunk->const_pool[lhs_idx];
        const Value& rhs = current_chunk->const_pool[rhs_idx];
        const TokenType op = expr->op.type;

        Value result;
        switch (op) {
            case TokenType::PLUS:
            case TokenType::MINUS:
            case TokenType::STAR:
            case TokenType::SLASH:
            case TokenType::PERCENT:
                if (!fold_arithmetic(op, lhs, rhs, result)) return false;
                break;
            case TokenType::EQUAL_EQUAL: result = Value(lhs == rhs); break;
            case TokenType::BANG_EQUAL:  result = Value(!(lhs == rhs)); break;
            case TokenType::LESS:
            case TokenType::LESS_EQUAL:
            case TokenType::GREATER:
            case TokenType::GREATER_EQUAL:
                if (!fold_comparison(op, lhs, rhs, result)) return false;
                break;
            case TokenType::AMP:
            case TokenType::PIPE:
            case TokenType::CARET:
            case TokenType::LESS_LESS:
            case TokenType::GREATER_GREATER:
                if (!fold_bitwise(op, lhs, rhs, result)) return false;
                break;
            default:
                return false;
        }

        pop_instructions(2);
        emit_instruction(OpCode::LOAD_CONST, make_constant(std::move(result)), expr->op.selection.line);
        return true;
    }

    bool Compiler::try_fold_unary(UnaryExpr* expr, uint32_t operand_idx) {
        const Value& operand = current_chunk->const_pool[operand_idx];

        Value result;
        switch (expr->op.type) {
            case TokenType::MINUS:
                if (operand.tag == Value::Tag::Int) {
                    result = Value(-operand.as_int);
                } else if (operand.tag == Value::Tag::Float) {
                    result = Value(-operand.as_float);
                } else {
                    return false;
                }
                break;
            case TokenType::NOT:
                result = Value(!vm.is_truthy(operand));
                break;
            case TokenType::TILDE:
                if (operand.tag != Value::Tag::Int) return false;
                result = Value(static_cast<int64_t>(~static_cast<uint64_t>(operand.as_int)));
                break;
            default:
                return false;
        }

        pop_instructions(1);
        emit_instruction(OpCode::LOAD_CONST, make_constant(std::move(result)), expr->op.selection.line);
        return true;
    }

    void Compiler::visit_binary(BinaryExpr *expr) {
        const size_t left_start = current_chunk->instr.size();
        expr->left->accept(this);

        const size_t right_start = current_chunk->instr.size();
        expr->right->accept(this);

        uint32_t lhs_idx = 0;
        uint32_t rhs_idx = 0;
        if (left_start + 1 == right_start &&
            right_start + 1 == current_chunk->instr.size() &&
            instruction_is_load_const(left_start, lhs_idx) &&
            instruction_is_load_const(right_start, rhs_idx) &&
            try_fold_binary(expr, lhs_idx, rhs_idx)) {
            return;
        }

        auto line = expr->op.selection.line;
        switch (expr->op.type) {
            case TokenType::PLUS: emit_instruction(OpCode::ADD, 0, line); break;
            case TokenType::MINUS: emit_instruction(OpCode::SUB, 0, line); break;
            case TokenType::STAR: emit_instruction(OpCode::MUL, 0, line); break;
            case TokenType::SLASH: emit_instruction(OpCode::DIV, 0, line); break;
            case TokenType::PERCENT: emit_instruction(OpCode::MOD, 0, line); break;
            case TokenType::EQUAL_EQUAL: emit_instruction(OpCode::EQ, 0, line); break;
            case TokenType::BANG_EQUAL: emit_instruction(OpCode::NEQ, 0, line); break;
            case TokenType::LESS: emit_instruction(OpCode::LT, 0, line); break;
            case TokenType::LESS_EQUAL: emit_instruction(OpCode::LTE, 0, line); break;
            case TokenType::GREATER: emit_instruction(OpCode::GT, 0, line); break;
            case TokenType::GREATER_EQUAL: emit_instruction(OpCode::GTE, 0, line); break;
            case TokenType::DOT_DOT: emit_instruction(OpCode::NEW_RANGE, 0, line); break;
            case TokenType::AMP: emit_instruction(OpCode::BAND, 0, line); break;
            case TokenType::PIPE: emit_instruction(OpCode::BOR, 0, line); break;
            case TokenType::CARET: emit_instruction(OpCode::BXOR, 0, line); break;
            case TokenType::LESS_LESS: emit_instruction(OpCode::SHL, 0, line); break;
            case TokenType::GREATER_GREATER: emit_instruction(OpCode::SHR, 0, line); break;
            default:
                reporter.report(expr->op.selection, ErrorType::Compile, "Unknown binary operator.");
                break;
        }
    }

    bool Compiler::try_emit_local_increment(AssignExpr* expr) {
        auto* bin = dynamic_cast<BinaryExpr*>(expr->value.get());
        if (!bin) return false;

        bool is_inc = bin->op.type == TokenType::PLUS;
        bool is_dec = bin->op.type == TokenType::MINUS;
        if (!is_inc && !is_dec) return false;

        auto* target = dynamic_cast<VariableExpr*>(bin->left.get());
        if (!target || target->name.lexeme != expr->name.lexeme) return false;

        auto* one = dynamic_cast<LiteralExpr*>(bin->right.get());
        if (!one || one->token.type != TokenType::INT) return false;

        int64_t step = 0;
        try {
            step = std::stoll(std::string(one->token.lexeme), nullptr, 0);
        } catch (const std::exception&) {
            return false;
        }
        if (step != 1) return false;

        const int arg = resolve_local(expr->name);
        if (arg == -1) return false;

        emit_instruction(is_inc ? OpCode::INC_LOCAL : OpCode::DEC_LOCAL,
                         static_cast<uint32_t>(arg), expr->name.selection.line);
        return true;
    }

    void Compiler::visit_expression(ExpressionStmt *stmt) {
        if (auto* assign = dynamic_cast<AssignExpr*>(stmt->expression.get())) {
            if (try_emit_local_increment(assign)) {
                return;
            }

            assign->value->accept(this);
            int arg = resolve_local(assign->name);
            if (arg != -1) {
                emit_instruction(OpCode::SET_LOCAL_POP, arg, assign->name.selection.line);
            } else if ((arg = resolve_upvalue(current_state, assign->name)) != -1) {
                emit_instruction(OpCode::SET_UPVALUE_POP, arg, assign->name.selection.line);
            } else {
                int slot = resolve_global_slot(assign->name);
                if (slot >= 0) {
                    emit_instruction(OpCode::SET_GLOBAL_SLOT_POP, slot, assign->name.selection.line);
                }
            }
        } else if (auto* mc = dynamic_cast<MethodCallExpr*>(stmt->expression.get())) {
            if (mc->method_name.lexeme == "append" && mc->arguments.size() == 1) {
                if (auto* var = dynamic_cast<VariableExpr*>(mc->callee.get())) {
                    int idx = resolve_local(var->name);
                    if (idx != -1) {
                        mc->arguments[0]->accept(this);
                        emit_instruction(OpCode::APPEND, static_cast<uint32_t>(idx), mc->paren.selection.line);
                        return;
                    }
                }
            }
            stmt->expression->accept(this);
            emit_instruction(OpCode::POP, 0, 1);
        } else {
            stmt->expression->accept(this);
            emit_instruction(OpCode::POP, 0, 1);
        }
    }

    void Compiler::visit_var_decl(VarDeclStmt *stmt) {
        if (stmt->initializer) {
            stmt->initializer->accept(this);
        } else {
            emit_instruction(OpCode::LOAD_CONST,  make_constant(Value()), 0);
        }
        if (current_state->scope_depth > 0) {
            current_state->locals.push_back(Local{stmt->name, current_state->scope_depth});
        } else {
            int slot = vm.declare_global(vm.intern_string(stmt->name.lexeme));
            emit_instruction(OpCode::DEFINE_GLOBAL_SLOT, slot, stmt->name.selection.line);
        }
    }

    void Compiler::visit_variable(VariableExpr *expr) {
        int arg = resolve_local(expr->name);
        if (arg != -1) {
            emit_instruction(OpCode::LOAD_LOCAL, arg, expr->name.selection.line);
        } else if ((arg = resolve_upvalue(current_state, expr->name)) != -1) {
            emit_instruction(OpCode::LOAD_UPVALUE, arg, expr->name.selection.line); 
        } else {
            int slot = resolve_global_slot(expr->name);
            if (slot < 0) return;
            emit_instruction(OpCode::LOAD_GLOBAL_SLOT, slot, expr->name.selection.line);
        }
    }

    void Compiler::visit_assign(AssignExpr *expr) {
        expr->value->accept(this);
        int arg = resolve_local(expr->name);
        if (arg != -1) {
            emit_instruction(OpCode::SET_LOCAL, arg, expr->name.selection.line);
        } else if ((arg = resolve_upvalue(current_state, expr->name)) != -1) {
            emit_instruction(OpCode::SET_UPVALUE, arg, expr->name.selection.line); 
        } else {
            int slot = resolve_global_slot(expr->name);
            if (slot < 0) return;
            emit_instruction(OpCode::SET_GLOBAL_SLOT, slot, expr->name.selection.line);
        }
    }

    void Compiler::visit_call(CallExpr *expr) {
        expr->callee->accept(this);

        for (const auto& arg: expr->args) {
            arg->accept(this);
        }

        emit_instruction(OpCode::CALL, expr->args.size(), expr->paren.selection.line);
    }

    void Compiler::visit_block(BlockStmt *stmt) {
        begin_scope();
        for (const auto& s : stmt->statements) {
            if (!s) continue;
            s->accept(this);
            if (dynamic_cast<ReturnStmt*>(s.get()) != nullptr) break;
        }
        end_scope();
    }

    void Compiler::visit_array(ArrayExpr *expr) {
        for (const auto& elements : expr->elements) {
            elements->accept(this);
        }

        emit_instruction(OpCode::NEW_ARRAY, expr->elements.size(), 1);
    }

    void Compiler::visit_tuple(TupleExpr *expr) {
        for (const auto& elements : expr->elements) {
            elements->accept(this);
        }

        emit_instruction(OpCode::NEW_TUPLE, expr->elements.size(), 1);
    }

    void Compiler::visit_method_call(MethodCallExpr *expr) {
        if (!expr->method_name.lexeme.empty() && expr->method_name.lexeme[0] == '_') {
            bool is_self = false;
            if (auto* var = dynamic_cast<VariableExpr*>(expr->callee.get())) {
                if (var->name.lexeme == "self") is_self = true;
            }
            if (!is_self) {
                reporter.report(expr->method_name.selection, ErrorType::Compile, "Cannot call private method starting with '_'.");
                return;
            }
        }

        if (try_emit_inline_higher_order(expr)) return;
        emit_normal_method_call(expr);
    }

    void Compiler::emit_normal_method_call(MethodCallExpr *expr) {
        expr->callee->accept(this);

        HeapIdx name_idx = vm.intern_string(expr->method_name.lexeme);
        uint32_t const_idx = make_constant(Value(Value::Tag::StringRef, name_idx));
        emit_instruction(OpCode::LOAD_CONST, const_idx, expr->method_name.selection.line);

        for (const auto& arg: expr->arguments) {
            arg->accept(this);
        }

        emit_instruction(OpCode::CALL_METHOD, expr->arguments.size(), expr->paren.selection.line);
    }

    bool Compiler::try_emit_inline_higher_order(MethodCallExpr *expr) {
        std::string_view name = expr->method_name.lexeme;
        bool is_map = name == "map";
        bool is_filter = name == "filter";
        if (!is_map && !is_filter) return false;
        if (expr->arguments.size() != 1) return false;
        FuncExpr* fn = dynamic_cast<FuncExpr*>(expr->arguments[0].get());
        if (!fn || fn->params.size() != 1) return false;
        size_t line = expr->paren.selection.line;

        Function synth;
        synth.name = is_map ? "__map_inline" : "__filter_inline";
        synth.arity = 2;
        synth.source_file = reporter.get_script_name();

        Chunk* enclosing_chunk = current_chunk;
        decltype(const_lookup) enclosing_lookup(std::move(const_lookup));

        CompileState* enclosing_state = current_state;
        CompileState state;
        state.enclosing = current_state;
        current_state = &state;
        current_chunk = &synth.chunk;
        current_state->scope_depth = 0;

        Token arr_tok(TokenType::IDENTIFIER, "@arr", expr->method_name.selection);
        Token fn_tok(TokenType::IDENTIFIER, "@fn", expr->method_name.selection);
        current_state->locals.push_back(Local{arr_tok, 0});
        current_state->locals.push_back(Local{fn_tok, 0});

        auto push_synth_hidden = [&](const char* hname) -> int {
            Token t(TokenType::IDENTIFIER, hname, expr->method_name.selection);
            current_state->locals.push_back(Local{t, current_state->scope_depth});
            return static_cast<int>(current_state->locals.size()) - 1;
        };

        uint32_t none_idx = make_constant(Value());
        emit_instruction(OpCode::NEW_ARRAY, 0, line);
        int out_idx = push_synth_hidden("@map_out");
        emit_instruction(OpCode::LOAD_CONST, none_idx, line);
        int tmp_idx = push_synth_hidden("@map_tmp");
        int tmp2_idx = -1;
        if (is_filter) {
            emit_instruction(OpCode::LOAD_CONST, none_idx, line);
            tmp2_idx = push_synth_hidden("@map_tmp2");
        }
        emit_instruction(OpCode::LOAD_LOCAL, 0, line);
        size_t guard_jump = emit_jump(OpCode::JUMP_IF_NOT_ARRAY, line);

        emit_instruction(OpCode::GET_ITER, 0, line);
        push_synth_hidden("@map_iter");

        size_t loop_start = current_chunk->instr.size();
        size_t exit_jump = emit_jump(OpCode::FOR_ITER, line);
        begin_scope();
        current_state->locals.push_back(Local{fn->params[0], current_state->scope_depth});
        int elem_idx = static_cast<int>(current_state->locals.size()) - 1;

        CompileState* saved_inline = inline_state;
        inline_state = current_state;
        inline_stack.push_back(InlineFrame{tmp_idx, tmp2_idx, elem_idx, loop_breaks.size(), {}});
        for (const auto& s : fn->body->statements) {
            if (!s) continue;
            s->accept(this);
            if (dynamic_cast<ReturnStmt*>(s.get()) != nullptr) break;
        }
        std::vector<size_t> ret_jumps = std::move(inline_stack.back().jumps);
        inline_stack.pop_back();
        inline_state = saved_inline;

        emit_instruction(OpCode::LOAD_CONST, none_idx, line);
        emit_instruction(OpCode::SET_LOCAL_POP, static_cast<uint32_t>(tmp_idx), line);
        if (is_filter) {
            emit_instruction(OpCode::LOAD_LOCAL, static_cast<uint32_t>(elem_idx), line);
            emit_instruction(OpCode::SET_LOCAL_POP, static_cast<uint32_t>(tmp2_idx), line);
        }

        size_t epilogue_pos = current_chunk->instr.size();
        end_scope();

        for (size_t j : ret_jumps) patch_jump_to(j, epilogue_pos);
        if (is_map) {
            emit_instruction(OpCode::LOAD_LOCAL, static_cast<uint32_t>(tmp_idx), line);
            emit_instruction(OpCode::APPEND, static_cast<uint32_t>(out_idx), line);
        } else {
            emit_instruction(OpCode::LOAD_LOCAL, static_cast<uint32_t>(tmp_idx), line);
            size_t skip_jump = emit_jump(OpCode::POP_JUMP_IF_FALSE, line);
            emit_instruction(OpCode::LOAD_LOCAL, static_cast<uint32_t>(tmp2_idx), line);
            emit_instruction(OpCode::APPEND, static_cast<uint32_t>(out_idx), line);
            patch_jump(skip_jump);
        }
        emit_loop(loop_start, line);
        patch_jump(exit_jump);

        int pops = is_filter ? 3 : 2;
        for (int i = 0; i < pops; ++i) emit_instruction(OpCode::POP, 0, line);
        emit_instruction(OpCode::RETURN, 0, line);

        patch_jump_to(guard_jump, current_chunk->instr.size());
        emit_instruction(OpCode::SET_LOCAL_POP, static_cast<uint32_t>(out_idx), line);
        emit_instruction(OpCode::POP, 0, line);
        emit_instruction(OpCode::LOAD_LOCAL, static_cast<uint32_t>(out_idx), line);
        HeapIdx slow_name_idx = vm.intern_string(name);
        uint32_t slow_const_idx = make_constant(Value(Value::Tag::StringRef, slow_name_idx));
        emit_instruction(OpCode::LOAD_CONST, slow_const_idx, line);
        emit_instruction(OpCode::LOAD_LOCAL, 1, line);
        emit_instruction(OpCode::CALL_METHOD, 1, line);
        emit_instruction(OpCode::RETURN, 0, line);

        for (const auto& uv : current_state->upvalues) {
            synth.upvalues.push_back(Function::UpvalueInfo{uv.index, uv.is_local});
        }
        synth.chunk.instr.push_back(encode(OpCode::Invalid, 0));
        synth.chunk.lines.push_back(0);
        synth.chunk.field_ic.resize(synth.chunk.instr.size());

        const_lookup = std::move(enclosing_lookup);
        current_chunk = enclosing_chunk;
        current_state = enclosing_state;

        HeapIdx synth_fn_idx = vm.alloc(Object(std::move(synth)));
        Value synth_val(Value::Tag::FuncRef, synth_fn_idx);
        uint32_t synth_const_idx = make_constant(synth_val);
        emit_instruction(OpCode::LOAD_CONST, synth_const_idx, line);
        emit_instruction(OpCode::CLOSURE, 0, line);
        expr->callee->accept(this);
        expr->arguments[0]->accept(this);
        emit_instruction(OpCode::CALL, 2, line);
        return true;
    }

    void Compiler::visit_if(IfStmt* stmt) {
        stmt->condition->accept(this);

        size_t then_jump = emit_jump(OpCode::POP_JUMP_IF_FALSE, 0);
        stmt->then_branch->accept(this);

        size_t else_jump = emit_jump(OpCode::JUMP, 0);

        patch_jump(then_jump);

        if (stmt->else_branch) {
            stmt->else_branch->accept(this);
        }

        patch_jump(else_jump);
    }

    void Compiler::visit_while(WhileStmt* stmt) {
        loop_breaks.push_back(std::vector<size_t>());
        loop_locals_start.push_back(current_state->locals.size());

        size_t loop_start = current_chunk->instr.size();
        loop_continue_targets.push_back(loop_start);
        stmt->condition->accept(this);

        size_t exit_jump = emit_jump(OpCode::POP_JUMP_IF_FALSE, 0);

        stmt->body->accept(this);

        emit_loop(loop_start, 0);

        patch_jump(exit_jump);

        for (size_t break_jump : loop_breaks.back()) {
            patch_jump(break_jump);
        }

        loop_breaks.pop_back();
        loop_locals_start.pop_back();
        loop_continue_targets.pop_back();
    }

    void Compiler::visit_for(ForStmt* stmt) {
        loop_breaks.push_back(std::vector<size_t>());
        loop_locals_start.push_back(current_state->locals.size());

        stmt->iterable->accept(this);

        emit_instruction(OpCode::GET_ITER, 0, stmt->var_name.selection.line);
        
        begin_scope(); 
        Token dummy_token(TokenType::IDENTIFIER, "@iterator", stmt->var_name.selection);
        current_state->locals.push_back(Local{dummy_token, current_state->scope_depth});

        size_t loop_start = current_chunk->instr.size();
        loop_continue_targets.push_back(loop_start);
        
        size_t exit_jump = emit_jump(OpCode::FOR_ITER, stmt->var_name.selection.line);
        
        begin_scope(); 
        current_state->locals.push_back(Local{stmt->var_name, current_state->scope_depth});
        
        stmt->body->accept(this);
        
        end_scope(); 
        
        emit_loop(loop_start, stmt->var_name.selection.line);
        
        patch_jump(exit_jump); 
        end_scope();           

        for (size_t break_jump : loop_breaks.back()) {
            patch_jump(break_jump);
        }

        loop_breaks.pop_back();
        loop_locals_start.pop_back();
        loop_continue_targets.pop_back();
    }

    void Compiler::visit_break(BreakStmt* stmt) {
        if (inline_state != nullptr && inline_state == current_state && !inline_stack.empty() &&
            loop_breaks.size() == inline_stack.back().loop_depth) {
            reporter.report(stmt->token.selection, ErrorType::Compile,
                        "Cannot use 'break' inside map/filter callback.");
            return;
        }
        if (loop_breaks.empty()) {
            reporter.report(stmt->token.selection, ErrorType::Compile, 
                        "Cannot use 'break' outside of a loop.");
            return;
        }

        size_t locals_to_pop = current_state->locals.size() - loop_locals_start.back();
        for (size_t i = 0; i < locals_to_pop; ++i) {
            emit_instruction(OpCode::POP, 0, stmt->token.selection.line);
        }

        // temporary jump we will patch this in loop later
        size_t break_jump = emit_jump(OpCode::JUMP, stmt->token.selection.line);
        loop_breaks.back().push_back(break_jump);
    }

    void Compiler::visit_continue(ContinueStmt* stmt) {
        if (loop_breaks.empty()) {
            reporter.report(stmt->token.selection, ErrorType::Compile, 
                        "Cannot use 'continue' outside of a loop.");
            return;
        }
        if (inline_state != nullptr && inline_state == current_state && !inline_stack.empty() &&
            loop_breaks.size() == inline_stack.back().loop_depth) {
            reporter.report(stmt->token.selection, ErrorType::Compile,
                        "Cannot use 'continue' inside map/filter callback. Return a value instead.");
            return;
        }

        // Emit POPs for all locals above loop_locals_start, preserving @iterator
        for (size_t i = current_state->locals.size(); i > loop_locals_start.back(); --i) {
            const Local& local = current_state->locals[i - 1];
            if (local.name.lexeme == "@iterator") break;
            if (local.on_stack) {
                emit_instruction(OpCode::POP, 0, stmt->token.selection.line);
            }
        }

        emit_loop(loop_continue_targets.back(), stmt->token.selection.line);
    }

    void Compiler::visit_logical(LogicalExpr* expr) {
        expr->left->accept(this);

        if (expr->op.type == TokenType::OR) {
            size_t else_jump = emit_jump(OpCode::JUMP_IF_TRUE, expr->op.selection.line);

            emit_instruction(OpCode::POP, 0, expr->op.selection.line);
            expr->right->accept(this);

            patch_jump(else_jump);
        } else if(expr->op.type == TokenType::AND) {
            size_t end_jump = emit_jump(OpCode::JUMP_IF_FALSE, expr->op.selection.line);
            
            emit_instruction(OpCode::POP, 0, expr->op.selection.line);
            expr->right->accept(this);

            patch_jump(end_jump);
        }
    }

    void Compiler::visit_unary(UnaryExpr* expr) {
        const size_t operand_start = current_chunk->instr.size();
        expr->right->accept(this);

        uint32_t operand_idx = 0;
        if (operand_start + 1 == current_chunk->instr.size() &&
            instruction_is_load_const(operand_start, operand_idx) &&
            try_fold_unary(expr, operand_idx)) {
            return;
        }

        switch (expr->op.type) {
            case TokenType::NOT: {
                emit_instruction(OpCode::NOT, 0, expr->op.selection.line);
                break;
            }
            case TokenType::MINUS: {
                emit_instruction(OpCode::NEG, 0, expr->op.selection.line);
                break;
            }
            case TokenType::PLUS: break;
            case TokenType::TILDE: {
                emit_instruction(OpCode::BNOT, 0, expr->op.selection.line);
                break;
            }
            default:
                reporter.report(expr->op.selection, ErrorType::Compile, "Unknown unary operator.");
                break;
        }
    }

    void Compiler::visit_index(IndexExpr* expr) {
        if (auto* callee_var = dynamic_cast<VariableExpr*>(expr->callee.get())) {
            int slot = resolve_local(callee_var->name);
            if (slot != -1) {
                expr->index->accept(this);
                emit_instruction(OpCode::INDEX_GET_LOCAL, static_cast<uint32_t>(slot), expr->bracket.selection.line);
                return;
            }
        }
        expr->callee->accept(this);
        expr->index->accept(this);
        emit_instruction(OpCode::GET_INDEX, 0, expr->bracket.selection.line);
    }

    void Compiler::visit_index_assign(IndexAssignExpr* expr) {
        if (auto* callee_var = dynamic_cast<VariableExpr*>(expr->callee.get())) {
            int slot = resolve_local(callee_var->name);
            if (slot != -1) {
                if (auto* bin = dynamic_cast<BinaryExpr*>(expr->value.get())) {
                    bool is_inc = bin->op.type == TokenType::PLUS;
                    bool is_dec = bin->op.type == TokenType::MINUS;
                    if (is_inc || is_dec) {
                        if (auto* left = dynamic_cast<IndexExpr*>(bin->left.get())) {
                            if (auto* left_callee = dynamic_cast<VariableExpr*>(left->callee.get())) {
                                if (left_callee->name.lexeme == callee_var->name.lexeme
                                    && resolve_local(left_callee->name) == slot) {
                                    if (auto* one = dynamic_cast<LiteralExpr*>(bin->right.get())) {
                                        if (one->token.type == TokenType::INT) {
                                            int64_t step = 0;
                                            try {
                                                step = std::stoll(std::string(one->token.lexeme), nullptr, 0);
                                            } catch (const std::exception&) {}
                                            if (step == 1) {
                                                expr->index->accept(this);
                                                OpCode op = is_inc ? OpCode::INC_INDEX_LOCAL : OpCode::DEC_INDEX_LOCAL;
                                                emit_instruction(op, static_cast<uint32_t>(slot), expr->bracket.selection.line);
                                                return;
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                expr->index->accept(this);
                expr->value->accept(this);
                emit_instruction(OpCode::INDEX_SET_LOCAL, static_cast<uint32_t>(slot), expr->bracket.selection.line);
                return;
            }
        }
        expr->callee->accept(this);
        expr->index->accept(this);
        expr->value->accept(this);
        emit_instruction(OpCode::SET_INDEX, 0, expr->bracket.selection.line);
    }

    void Compiler::visit_func_decl(FuncDeclStmt* stmt) {
        int slot = vm.declare_global(vm.intern_string(stmt->name.lexeme));
        HeapIdx fn_idx = compile_function(stmt->params, stmt->body.get(), stmt->name.lexeme);
        
        Value fn_val(Value::Tag::FuncRef, fn_idx);
        uint32_t fn_const_idx = make_constant(fn_val);

        emit_instruction(OpCode::LOAD_CONST, fn_const_idx, stmt->name.selection.line);
        emit_instruction(OpCode::CLOSURE, 0, stmt->name.selection.line);
        emit_instruction(OpCode::DEFINE_GLOBAL_SLOT, slot, stmt->name.selection.line);
    }

    void Compiler::visit_func_expr(FuncExpr* expr) {
        HeapIdx fn_idx = compile_function(expr->params, expr->body.get(), "lambda");
        Value fn_val(Value::Tag::FuncRef, fn_idx);
        uint32_t fn_const_idx = make_constant(fn_val);
        
        emit_instruction(OpCode::LOAD_CONST, fn_const_idx, 0);
        emit_instruction(OpCode::CLOSURE, 0, 0);
    }

    void Compiler::visit_return(ReturnStmt* stmt) {
        if (inline_state != nullptr && inline_state == current_state && !inline_stack.empty()) {
            if (stmt->value) {
                stmt->value->accept(this);
            } else {
                uint32_t nil_idx = make_constant(Value());
                emit_instruction(OpCode::LOAD_CONST, nil_idx, 0);
            }
            InlineFrame& fr = inline_stack.back();
            emit_instruction(OpCode::SET_LOCAL_POP, static_cast<uint32_t>(fr.tmp_idx), 0);
            if (fr.tmp2_idx >= 0) {
                emit_instruction(OpCode::LOAD_LOCAL, static_cast<uint32_t>(fr.elem_idx), 0);
                emit_instruction(OpCode::SET_LOCAL_POP, static_cast<uint32_t>(fr.tmp2_idx), 0);
            }
            fr.jumps.push_back(emit_jump(OpCode::JUMP, 0));
            return;
        }
        if (current_state->is_init) {
            bool is_returning_self = false;
            if (stmt->value) {
                if (auto* var_expr = dynamic_cast<VariableExpr*>(stmt->value.get())) {
                    if (var_expr->name.lexeme == "self") {
                        is_returning_self = true;
                    }
                }
            }

            if (is_returning_self) {
                // load self directly and return
                emit_instruction(OpCode::LOAD_LOCAL, 0, 0);
            } else {
                if (stmt->value) {
                    stmt->value->accept(this);
                    emit_instruction(OpCode::POP, 0, 0);
                }
                emit_instruction(OpCode::LOAD_LOCAL, 0, 0);
            }
        } else {
            if (stmt->value) {
                stmt->value->accept(this);
            } else {
                uint32_t nil_idx = make_constant(Value());
                emit_instruction(OpCode::LOAD_CONST, nil_idx, 0);
            }
        }
        emit_instruction(OpCode::RETURN, 0, 0);
    }

    void Compiler::visit_struct_decl(StructDeclStmt* stmt) {
        int slot = vm.declare_global(vm.intern_string(stmt->name.lexeme));

        StructType type;
        for (size_t i = 0; i < stmt->fields.size(); ++i) {
            HeapIdx field_id = vm.intern_string(stmt->fields[i].lexeme);
            type.field_names.push_back(field_id);
            if (stmt->fields.size() > 8) {
                type.field_map[field_id] = i;
            }
        }
        for (auto& method : stmt->methods) {
            HeapIdx fn_idx = compile_function(method->params, method->body.get(), method->name.lexeme);
            HeapIdx method_name_id = vm.intern_string(method->name.lexeme);
            type.methods[method_name_id] = fn_idx;

            if (auto special = get_special_method_enum(method->name.lexeme)) {
                type.special_methods[static_cast<size_t>(*special)] = fn_idx;
            }
        }
        HeapIdx type_idx = vm.alloc(Object(type));
        Value type_val(Value::Tag::StructTypeRef, type_idx);
        uint32_t const_idx = make_constant(type_val);
        emit_instruction(OpCode::LOAD_CONST, const_idx, stmt->name.selection.line);
        emit_instruction(OpCode::DEFINE_GLOBAL_SLOT, slot, stmt->name.selection.line);
    }

    void Compiler::visit_get_field(GetFieldExpr* expr) {
        if (!expr->name.lexeme.empty() && expr->name.lexeme[0] == '_') {
            bool is_self = false;
            if (auto* var = dynamic_cast<VariableExpr*>(expr->obj.get())) {
                if (var->name.lexeme == "self") is_self = true;
            }
            if (!is_self) {
                reporter.report(expr->name.selection, ErrorType::Compile, "Cannot access private member starting with '_'.");
                return;
            }
        }
        
        expr->obj->accept(this);
        HeapIdx field_id = vm.intern_string(expr->name.lexeme);
        emit_instruction(OpCode::GET_FIELD, field_id, expr->name.selection.line);
    }

    void Compiler::visit_set_field(SetFieldExpr* expr) {
        if (!expr->name.lexeme.empty() && expr->name.lexeme[0] == '_') {
            bool is_self = false;
            if (auto* var = dynamic_cast<VariableExpr*>(expr->obj.get())) {
                if (var->name.lexeme == "self") is_self = true;
            }
            if (!is_self) {
                reporter.report(expr->name.selection, ErrorType::Compile, "Cannot modify private member starting with '_'.");
                return;
            }
        }

        expr->obj->accept(this);
        expr->value->accept(this);
        HeapIdx field_id = vm.intern_string(expr->name.lexeme);
        emit_instruction(OpCode::SET_FIELD, field_id, expr->name.selection.line);
    }

    void Compiler::visit_implicit_string(ImplicitStringExpr* expr) {
        HeapIdx idx = vm.intern_string(expr->token.lexeme);
        Value v(Value::Tag::StringRef, idx);
        uint32_t const_idx = make_constant(v);
        emit_instruction(OpCode::LOAD_CONST, const_idx, expr->token.selection.line);
    }

    void Compiler::visit_map_expr(MapExpr* expr) {
        for (const auto& entry : expr->entries) {
            entry.first->accept(this);
            entry.second->accept(this);
        }
        emit_instruction(OpCode::NEW_MAP, expr->entries.size(), 0);
    }
    
    void Compiler::visit_call_kw_expr(CallKwExpr* expr) {
        expr->callee->accept(this);
        for (const auto& kwarg : expr->kwargs) {
            HeapIdx idx = vm.intern_string(kwarg.first.lexeme);
            Value v(Value::Tag::StringRef, idx);
            uint32_t const_idx = make_constant(v);
            emit_instruction(OpCode::LOAD_CONST, const_idx, expr->paren.selection.line);
            
            kwarg.second->accept(this);
        }
        emit_instruction(OpCode::CALL_KW, expr->kwargs.size(), expr->paren.selection.line);
    }

    void Compiler::visit_yield_expr(YieldExpr* expr) {
        if (expr->value) {
            expr->value->accept(this);
        } else {
            uint32_t none_idx = make_constant(Value());
            emit_instruction(OpCode::LOAD_CONST, none_idx, expr->token.selection.line);
        }
        emit_instruction(OpCode::YIELD, 0, expr->token.selection.line);
    }


}
