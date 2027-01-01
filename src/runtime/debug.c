// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

#include <stdio.h>

#include "debug.h"
#include "value.h"
#include "object.h"

void disassembleChunk(Chunk *chunk, const char *name) {
  if (!chunk) return;
  printf("== %s ==\n", name ? name : "<chunk>");

  for (int offset = 0; offset < chunk->count;) {
    offset = disassembleInstruction(chunk, offset);
  }
}

static int simpleInstruction(const char *name, int offset) {
  printf("%s\n", name);
  return offset + 1;
}

static int byteInstruction(const char *name, Chunk *chunk, int offset) {
  if (offset + 1 >= chunk->count) {
    printf("%-16s <truncated>\n", name);
    return chunk->count;
  }
  uint8_t slot = chunk->code[offset + 1];
  printf("%-16s %4d\n", name, slot);
  return offset + 2;
}

static int jumpInstruction(const char *name, int sign, Chunk *chunk, int offset) {
  if (offset + 2 >= chunk->count) {
    printf("%-16s <truncated>\n", name);
    return chunk->count;
  }
  uint16_t jump = (uint16_t)(chunk->code[offset + 1] << 8) | chunk->code[offset + 2];
  printf("%-16s %4d -> %d\n", name, offset, offset + 3 + sign * jump);
  return offset + 3;
}

static int constantInstruction(const char *name, Chunk *chunk, int offset) {
  if (offset + 1 >= chunk->count) {
    printf("%-16s <truncated>\n", name);
    return chunk->count;
  }
  u8 constant = chunk->code[offset + 1];
  printf("%-16s %4d '", name, constant);
  if (constant < chunk->constants.count) {
    printValue(chunk->constants.values[constant]);
  } else {
    printf("<invalid>");
  }
  printf("'\n");
  return offset + 2;
}

static int constantLongInstruction(const char *name, Chunk *chunk, int offset) {
  if (offset + 3 >= chunk->count) {
    printf("%-16s <truncated>\n", name);
    return chunk->count;
  }
  uint32_t constant = (uint32_t)chunk->code[offset + 1] |
                      ((uint32_t)chunk->code[offset + 2] << 8) |
                      ((uint32_t)chunk->code[offset + 3] << 16);
  printf("%-16s %4u '", name, constant);
  if (constant < (uint32_t)chunk->constants.count) {
    printValue(chunk->constants.values[constant]);
  } else {
    printf("<invalid>");
  }
  printf("'\n");
  return offset + 4;
}

static int invokeInstruction(const char *name, Chunk *chunk, int offset) {
  if (offset + 2 >= chunk->count) {
    printf("%-16s <truncated>\n", name);
    return chunk->count;
  }
  uint8_t constant = chunk->code[offset + 1];
  uint8_t argCount = chunk->code[offset + 2];
  printf("%-16s (%d args) %4d '", name, argCount, constant);
  if (constant < chunk->constants.count) {
    printValue(chunk->constants.values[constant]);
  } else {
    printf("<invalid>");
  }
  printf("'\n");
  return offset + 3;
}

int disassembleInstruction(Chunk *chunk, int offset) {
  if (!chunk || offset < 0 || offset >= chunk->count) return offset + 1;
  printf("%04d ", offset);

  if (chunk->lines != NULL) {
    if (offset > 0 && chunk->lines[offset] == chunk->lines[offset - 1]) {
      printf("   | ");
    } else {
      printf("%4d ", chunk->lines[offset]);
    }
  } else {
    printf("   ? ");
  }

  u8 instruction = chunk->code[offset];
  switch (instruction) {
  case OP_CONSTANT:      return constantInstruction("OP_CONSTANT", chunk, offset);
  case OP_CONSTANT_LONG: return constantLongInstruction("OP_CONSTANT_LONG", chunk, offset);
  case OP_NOP:           return simpleInstruction("OP_NOP", offset);
  case OP_NIL:           return simpleInstruction("OP_NIL", offset);
  case OP_TRUE:          return simpleInstruction("OP_TRUE", offset);
  case OP_FALSE:         return simpleInstruction("OP_FALSE", offset);
  case OP_POP:           return simpleInstruction("OP_POP", offset);
  case OP_ACTOR_SEND:    return simpleInstruction("OP_ACTOR_SEND", offset);
  case OP_ACTOR_REQUEST: return simpleInstruction("OP_ACTOR_REQUEST", offset);
  case OP_DUP:           return simpleInstruction("OP_DUP", offset);
  case OP_BUILD_LIST:    return byteInstruction("OP_BUILD_LIST", chunk, offset);
  case OP_BUILD_MAP:     return byteInstruction("OP_BUILD_MAP", chunk, offset);
  case OP_GET_INDEX:     return simpleInstruction("OP_GET_INDEX", offset);
  case OP_SET_INDEX:     return simpleInstruction("OP_SET_INDEX", offset);
  case OP_GET_LOCAL:     return byteInstruction("OP_GET_LOCAL", chunk, offset);
  case OP_GET_LOCAL_0:   return simpleInstruction("OP_GET_LOCAL_0", offset);
  case OP_GET_LOCAL_1:   return simpleInstruction("OP_GET_LOCAL_1", offset);
  case OP_GET_LOCAL_2:   return simpleInstruction("OP_GET_LOCAL_2", offset);
  case OP_GET_LOCAL_3:   return simpleInstruction("OP_GET_LOCAL_3", offset);
  case OP_SET_LOCAL:     return byteInstruction("OP_SET_LOCAL", chunk, offset);
  case OP_SET_LOCAL_0:   return simpleInstruction("OP_SET_LOCAL_0", offset);
  case OP_SET_LOCAL_1:   return simpleInstruction("OP_SET_LOCAL_1", offset);
  case OP_SET_LOCAL_2:   return simpleInstruction("OP_SET_LOCAL_2", offset);
  case OP_SET_LOCAL_3:   return simpleInstruction("OP_SET_LOCAL_3", offset);
  case OP_INC_LOCAL:     return byteInstruction("OP_INC_LOCAL", chunk, offset);
  case OP_DEC_LOCAL:     return byteInstruction("OP_DEC_LOCAL", chunk, offset);
  case OP_GET_GLOBAL:    return constantInstruction("OP_GET_GLOBAL", chunk, offset);
  case OP_GET_GLOBAL_LONG: return constantLongInstruction("OP_GET_GLOBAL_LONG", chunk, offset);
  case OP_DEFINE_GLOBAL: return constantInstruction("OP_DEFINE_GLOBAL", chunk, offset);
  case OP_DEFINE_GLOBAL_LONG: return constantLongInstruction("OP_DEFINE_GLOBAL_LONG", chunk, offset);
  case OP_SET_GLOBAL:    return constantInstruction("OP_SET_GLOBAL", chunk, offset);
  case OP_SET_GLOBAL_LONG: return constantLongInstruction("OP_SET_GLOBAL_LONG", chunk, offset);
  case OP_GET_UPVALUE:   return byteInstruction("OP_GET_UPVALUE", chunk, offset);
  case OP_SET_UPVALUE:   return byteInstruction("OP_SET_UPVALUE", chunk, offset);
  case OP_GET_PROPERTY:  return constantInstruction("OP_GET_PROPERTY", chunk, offset);
  case OP_GET_PROPERTY_LONG: return constantLongInstruction("OP_GET_PROPERTY_LONG", chunk, offset);
  case OP_SET_PROPERTY:  return constantInstruction("OP_SET_PROPERTY", chunk, offset);
  case OP_SET_PROPERTY_LONG: return constantLongInstruction("OP_SET_PROPERTY_LONG", chunk, offset);
  case OP_GET_SUPER:     return constantInstruction("OP_GET_SUPER", chunk, offset);
  case OP_GET_SUPER_LONG: return constantLongInstruction("OP_GET_SUPER_LONG", chunk, offset);
  case OP_EQUAL:         return simpleInstruction("OP_EQUAL", offset);
  case OP_NOT_EQUAL:     return simpleInstruction("OP_NOT_EQUAL", offset);
  case OP_GREATER:       return simpleInstruction("OP_GREATER", offset);
  case OP_GREATER_EQUAL: return simpleInstruction("OP_GREATER_EQUAL", offset);
  case OP_LESS:          return simpleInstruction("OP_LESS", offset);
  case OP_LESS_EQUAL:    return simpleInstruction("OP_LESS_EQUAL", offset);
  case OP_ADD:           return simpleInstruction("OP_ADD", offset);
  case OP_SUBTRACT:      return simpleInstruction("OP_SUBTRACT", offset);
  case OP_MULTIPLY:      return simpleInstruction("OP_MULTIPLY", offset);
  case OP_DIVIDE:        return simpleInstruction("OP_DIVIDE", offset);
  case OP_MODULO:        return simpleInstruction("OP_MODULO", offset);
  case OP_NOT:           return simpleInstruction("OP_NOT", offset);
  case OP_NEGATE:        return simpleInstruction("OP_NEGATE", offset);
  case OP_BIT_AND:       return simpleInstruction("OP_BIT_AND", offset);
  case OP_BIT_OR:        return simpleInstruction("OP_BIT_OR", offset);
  case OP_BIT_XOR:       return simpleInstruction("OP_BIT_XOR", offset);
  case OP_BIT_NOT:       return simpleInstruction("OP_BIT_NOT", offset);
  case OP_LEFT_SHIFT:    return simpleInstruction("OP_LEFT_SHIFT", offset);
  case OP_RIGHT_SHIFT:   return simpleInstruction("OP_RIGHT_SHIFT", offset);
  case OP_MAT_MUL:       return simpleInstruction("OP_MAT_MUL", offset);
  case OP_PRINT:         return simpleInstruction("OP_PRINT", offset);
  case OP_JUMP:          return jumpInstruction("OP_JUMP", 1, chunk, offset);
  case OP_JUMP_IF_FALSE: return jumpInstruction("OP_JUMP_IF_FALSE", 1, chunk, offset);
  case OP_POP_JUMP_IF_FALSE: return jumpInstruction("OP_POP_JUMP_IF_FALSE", 1, chunk, offset);
  case OP_JUMP_IF_NIL:     return jumpInstruction("OP_JUMP_IF_NIL", 1, chunk, offset);
  case OP_JUMP_IF_NOT_NIL: return jumpInstruction("OP_JUMP_IF_NOT_NIL", 1, chunk, offset);
  case OP_LOOP:          return jumpInstruction("OP_LOOP", -1, chunk, offset);
  case OP_CALL:          return byteInstruction("OP_CALL", chunk, offset);
  case OP_CALL_SELF:     return byteInstruction("OP_CALL_SELF", chunk, offset);
  case OP_INVOKE:        return invokeInstruction("OP_INVOKE", chunk, offset);
  case OP_SUPER_INVOKE:  return invokeInstruction("OP_SUPER_INVOKE", chunk, offset);
  case OP_CLOSURE: {
    if (offset + 1 >= chunk->count) {
      printf("OP_CLOSURE <truncated>\n");
      return chunk->count;
    }
  case OP_CLOSURE_LONG: {
    if (offset + 3 >= chunk->count) {
      printf("OP_CLOSURE_LONG <truncated>\n");
      return chunk->count;
    }
    int cur = offset + 1;
    uint32_t constant = (uint32_t)chunk->code[cur] | ((uint32_t)chunk->code[cur + 1] << 8) | ((uint32_t)chunk->code[cur + 2] << 16);
    cur += 3;
    printf("%-16s %4u ", "OP_CLOSURE_LONG", constant);
    if (constant < (uint32_t)chunk->constants.count) {
      printValue(chunk->constants.values[constant]);
      printf("\n");
      if (IS_FUNCTION(chunk->constants.values[constant])) {
        ObjFunction *function = AS_FUNCTION(chunk->constants.values[constant]);
        for (int j = 0; j < function->upvalueCount && cur + 1 < chunk->count; j++) {
          int isLocal = chunk->code[cur++];
          int index = chunk->code[cur++];
          printf("%04d    |                     %s %d\n", cur - 2, isLocal ? "local" : "upvalue", index);
        }
      }
    } else {
      printf("<invalid>\n");
    }
    return cur;
  }
    int cur = offset + 1;
    uint8_t constant = chunk->code[cur++];
    printf("%-16s %4d ", "OP_CLOSURE", constant);
    if (constant < chunk->constants.count) {
      printValue(chunk->constants.values[constant]);
      printf("\n");
      if (IS_FUNCTION(chunk->constants.values[constant])) {
        ObjFunction *function = AS_FUNCTION(chunk->constants.values[constant]);
        for (int j = 0; j < function->upvalueCount && cur + 1 < chunk->count; j++) {
          int isLocal = chunk->code[cur++];
          int index = chunk->code[cur++];
          printf("%04d    |                     %s %d\n", cur - 2, isLocal ? "local" : "upvalue", index);
        }
      }
    } else {
      printf("<invalid>\n");
    }
    return cur;
  }
  case OP_CLOSE_UPVALUE: return simpleInstruction("OP_CLOSE_UPVALUE", offset);
  case OP_RETURN:        return simpleInstruction("OP_RETURN", offset);
  case OP_CLASS:         return constantInstruction("OP_CLASS", chunk, offset);
  case OP_CLASS_LONG: return constantLongInstruction("OP_CLASS_LONG", chunk, offset);
  case OP_INHERIT:       return simpleInstruction("OP_INHERIT", offset);
  case OP_METHOD:        return constantInstruction("OP_METHOD", chunk, offset);
  case OP_METHOD_LONG: return constantLongInstruction("OP_METHOD_LONG", chunk, offset);
  case OP_USE:           return constantInstruction("OP_USE", chunk, offset);
  case OP_USE_LONG: return constantLongInstruction("OP_USE_LONG", chunk, offset);
  case OP_TRY:           return jumpInstruction("OP_TRY", 1, chunk, offset);
  case OP_CATCH:         return simpleInstruction("OP_CATCH", offset);
  case OP_END_TRY:       return simpleInstruction("OP_END_TRY", offset);
  case OP_INTERFACE:     return constantInstruction("OP_INTERFACE", chunk, offset);
  case OP_INTERFACE_LONG: return constantLongInstruction("OP_INTERFACE_LONG", chunk, offset);
  case OP_TRAIT:         return constantInstruction("OP_TRAIT", chunk, offset);
  case OP_TRAIT_LONG: return constantLongInstruction("OP_TRAIT_LONG", chunk, offset);
  case OP_IMPLEMENT:     return simpleInstruction("OP_IMPLEMENT", offset);
  case OP_INTENT: {
    if (offset + 5 >= chunk->count) return chunk->count;
    printf("%-16s %4d\n", "OP_INTENT", chunk->code[offset + 1]);
    return offset + 6;
  }
  case OP_INTENT_LONG: {
    if (offset + 7 >= chunk->count) return chunk->count;
    uint32_t cidx = (uint32_t)chunk->code[offset + 1] | ((uint32_t)chunk->code[offset + 2] << 8) | ((uint32_t)chunk->code[offset + 3] << 16);
    printf("%-16s %4u\n", "OP_INTENT_LONG", cidx);
    return offset + 8;
  }
  case OP_RESOLVER: {
    if (offset + 5 >= chunk->count) return chunk->count;
    printf("%-16s %4d\n", "OP_RESOLVER", chunk->code[offset + 1]);
    return offset + 6;
  }
  case OP_RESOLVER_LONG: {
    if (offset + 7 >= chunk->count) return chunk->count;
    uint32_t nameIdx = (uint32_t)chunk->code[offset + 1] | ((uint32_t)chunk->code[offset + 2] << 8) | ((uint32_t)chunk->code[offset + 3] << 16);
    printf("%-16s %4u\n", "OP_RESOLVER_LONG", nameIdx);
    return offset + 8;
  }
  case OP_MAKE_FOREIGN:  return simpleInstruction("OP_MAKE_FOREIGN", offset);
  case OP_MAKE_TENSOR: {
    if (offset + 5 >= chunk->count) return chunk->count;
    int dimCount = chunk->code[offset + 1];
    printf("%-16s dims=%d\n", "OP_MAKE_TENSOR", dimCount);
    int nextOffset = offset + 6 + dimCount * 4;
    return nextOffset <= chunk->count ? nextOffset : chunk->count;
  }
  case OP_UNWRAP:        return simpleInstruction("OP_UNWRAP", offset);
  case OP_CONTEXT:       return constantInstruction("OP_CONTEXT", chunk, offset);
  case OP_CONTEXT_LONG: return constantLongInstruction("OP_CONTEXT_LONG", chunk, offset);
  case OP_LAYER:         return constantInstruction("OP_LAYER", chunk, offset);
  case OP_LAYER_LONG: return constantLongInstruction("OP_LAYER_LONG", chunk, offset);
  case OP_ACTIVATE:      return simpleInstruction("OP_ACTIVATE", offset);
  case OP_END_ACTIVATE:  return simpleInstruction("OP_END_ACTIVATE", offset);
  case OP_HALT:          return simpleInstruction("OP_HALT", offset);
  default:
    printf("Unknown opcode %d\n", instruction);
    return offset + 1;
  }
}
