#pragma once
#include <cstdint>
#include <vector>

namespace pyle {
    struct Value;

    enum class OpCode: uint8_t {
        LOAD_CONST,
        LOAD_LOCAL,
        SET_LOCAL,
        LOAD_GLOBAL_SLOT,
        SET_GLOBAL_SLOT,
        DEFINE_GLOBAL_SLOT,
        SET_LOCAL_POP,
        INC_LOCAL,
        DEC_LOCAL,
        SET_GLOBAL_SLOT_POP,
        GET_ITER,
        FOR_ITER,  
        NEW_RANGE,       
        CLOSURE,
        LOAD_UPVALUE,       
        SET_UPVALUE,         
        SET_UPVALUE_POP,  
        GET_FIELD,
        SET_FIELD,     
        ADD,
        SUB,
        MUL,
        DIV,
        MOD,
        NEG,
        EQ,
        NEQ,
        LT,
        LTE,
        GT,
        GTE,
        NOT,
        JUMP,
        JUMP_IF_FALSE,
        JUMP_IF_TRUE,
        POP_JUMP_IF_FALSE,
        POP_JUMP_IF_TRUE,
        LOOP,
        CALL,
        CALL_METHOD,
        RETURN,
        POP,
        NEW_ARRAY,
        NEW_MAP,     
        CALL_KW,
        GET_INDEX,
        SET_INDEX,
        YIELD,
        HALT,
        APPEND,
        JUMP_IF_NOT_ARRAY,
        CLOSE_UPVALUES,
        BAND,
        BOR,
        BXOR,
        SHL,
        SHR,
        BNOT,
        INDEX_GET_LOCAL,
        INDEX_SET_LOCAL,
        INC_INDEX_LOCAL,
        DEC_INDEX_LOCAL,
        NEW_TUPLE,
        Invalid = 0xFF
    };

    inline uint32_t encode(OpCode op, const uint32_t operand = 0) {
        return (static_cast<uint32_t>(operand) << 8) | static_cast<uint32_t>(op);
    }
    inline OpCode   get_op (const uint32_t instr) { return static_cast<OpCode>(instr & 0xFF); }
    inline uint32_t get_operand (const uint32_t instr) { return instr >> 8; }

    struct FieldIC {
        size_t type_idx = static_cast<size_t>(-1);
        size_t offset = 0;
    };

    struct Chunk {
        std::vector<uint32_t> instr;
        std::vector<Value>    const_pool;
        std::vector<size_t>   lines;
        std::vector<FieldIC>  field_ic;
    };
}