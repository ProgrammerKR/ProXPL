// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

#ifndef PROX_BYTECODE_H
#define PROX_BYTECODE_H

#include "common.h"
#include "value.h"

#define AM_CONST 1

#ifndef OP_PUSH_CONST
#define OP_PUSH_CONST OP_CONSTANT
#endif

// OpCodes
typedef enum {
  OP_CONSTANT,
  OP_CONSTANT_LONG,
  OP_NOP,
  OP_NIL,
  OP_TRUE,
  OP_FALSE,
  OP_POP,
  OP_DUP,
  OP_BUILD_LIST,
  OP_BUILD_MAP,
  OP_GET_INDEX,
  OP_SET_INDEX,
  OP_GET_LOCAL,
  OP_GET_LOCAL_0,
  OP_GET_LOCAL_1,
  OP_GET_LOCAL_2,
  OP_GET_LOCAL_3,
  OP_SET_LOCAL,
  OP_SET_LOCAL_0,
  OP_SET_LOCAL_1,
  OP_SET_LOCAL_2,
  OP_SET_LOCAL_3,
  OP_GET_GLOBAL,
  OP_DEFINE_GLOBAL,
  OP_SET_GLOBAL,
  OP_GET_UPVALUE,
  OP_SET_UPVALUE,
  OP_GET_PROPERTY,
  OP_SET_PROPERTY,
  OP_GET_SUPER,
  OP_EQUAL,
  OP_GREATER,
  OP_LESS,
  OP_ADD,
  OP_SUBTRACT,
  OP_MULTIPLY,
  OP_DIVIDE,
  OP_NOT,
  OP_NEGATE,
  OP_PRINT,
  OP_JUMP,
  OP_JUMP_IF_FALSE,
  OP_LOOP,
  OP_CALL,
  OP_INVOKE,
  OP_SUPER_INVOKE,
  OP_CLOSURE,
  OP_CLOSE_UPVALUE,
  OP_RETURN,
  OP_CLASS,
  OP_INHERIT,
  OP_METHOD,
  OP_USE,
  OP_TRY,
  OP_CATCH,
  OP_CONTEXT,
  OP_LAYER,
  OP_ACTIVATE,
  OP_END_ACTIVATE,

  OP_END_TRY,
  OP_INTERFACE, // Deprecated, keep for backward compatibility
  OP_TRAIT,
  OP_IMPLEMENT,
  OP_INTENT,
  OP_RESOLVER,
  OP_MAKE_FOREIGN,
  OP_MODULO,
  OP_BIT_AND,
  OP_BIT_OR,
  OP_BIT_XOR,
  OP_BIT_NOT,
  OP_LEFT_SHIFT,
  OP_RIGHT_SHIFT,
  OP_MAT_MUL, // @ operator
  OP_MAKE_TENSOR,
  OP_UNWRAP,
  OP_LESS_EQUAL,
  OP_GREATER_EQUAL,
  OP_NOT_EQUAL,
  OP_POP_JUMP_IF_FALSE,
  OP_CALL_SELF,
  OP_INC_LOCAL,
  OP_DEC_LOCAL,
  OP_POWER,
  OP_THROW,
  // Long-index twins of the single-byte constant-operand opcodes
  // below. When a chunk's constant pool grows past 255 entries,
  // operands are emitted in these forms with a 3-byte little-endian
  // index (24-bit pool capacity), mirroring OP_CONSTANT_LONG.
  // Short forms remain valid everywhere they were before.
  OP_GET_GLOBAL_LONG,
  OP_DEFINE_GLOBAL_LONG,
  OP_SET_GLOBAL_LONG,
  OP_GET_PROPERTY_LONG,
  OP_SET_PROPERTY_LONG,
  OP_GET_SUPER_LONG,
  OP_CLOSURE_LONG,
  OP_CLASS_LONG,
  OP_METHOD_LONG,
  OP_USE_LONG,
  OP_INTERFACE_LONG,
  OP_TRAIT_LONG,
  OP_CONTEXT_LONG,
  OP_LAYER_LONG,
  OP_INTENT_LONG,
  OP_RESOLVER_LONG,
  // Actor messaging (synchronous dispatch; see actorDispatch in
  // vm_helpers.c). Stack layout: [receiver, message] -> [result].
  // The message is a string tag for named sends (counter ! Inc)
  // or an arbitrary payload value for generic receives.
  OP_ACTOR_SEND,
  OP_ACTOR_REQUEST,
  // Conditional nil jumps (pop the tested value, like
  // OP_POP_JUMP_IF_FALSE). Back ?. safe navigation and ?? coalesce.
  OP_JUMP_IF_NIL,
  OP_JUMP_IF_NOT_NIL,
  OP_HALT = 0xFF
} OpCode;

typedef struct {
    size_t start_ip;
    size_t end_ip;
    size_t handler_ip;
    int stack_depth;
} ExceptionHandler;

typedef struct {
    ExceptionHandler *handlers;
    int count;
    int capacity;
} ExceptionHandlerTable;

struct Chunk {
  int count;
  int capacity;
  uint8_t *code;
  int *lines;
  ValueArray constants;
  ExceptionHandlerTable exceptionHandlers;
};

void initChunk(Chunk *chunk);
void freeChunk(Chunk *chunk);
void writeChunk(Chunk *chunk, uint8_t byte, int line);
int addConstant(Chunk *chunk, Value value);
Value consttable_get(const Chunk *chunk, size_t idx);
void addExceptionHandler(Chunk *chunk, size_t start, size_t end, size_t handler);
void addExceptionHandlerWithDepth(Chunk *chunk, size_t start, size_t end, size_t handler, int stackDepth);

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint8_t endianness;
    uint8_t reserved;
} PXBC_Header;

// File serialization
int dumpPXBC(const char *path, const Chunk *chunk);
int loadPXBC(const char *path, Chunk *out);

// LEB128 Utilities
uint64_t read_uleb128_from(const uint8_t *buf, size_t buf_len, size_t *out_read);
int64_t read_sleb128_from(const uint8_t *buf, size_t buf_len, size_t *out_read);

// Emission helpers
void emit_opcode(Chunk *chunk, OpCode op);
void emit_u8(Chunk *chunk, uint8_t x);
void emit_u16_le(Chunk *chunk, uint16_t x);
void emit_u32_le(Chunk *chunk, uint32_t x);
void emit_uleb128(Chunk *chunk, uint64_t value);
void emit_sleb128(Chunk *chunk, int64_t value);

#endif // PROX_BYTECODE_H
