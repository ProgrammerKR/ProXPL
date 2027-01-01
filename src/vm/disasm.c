// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.
//

/*
  Disassembler utility: reads a chunk and prints a human-readable
  listing of instructions with constant annotations.
*/
#include "../../include/bytecode.h"
#include "../../include/value.h"
#include "../../include/object.h"
#include <stdio.h>
#include <inttypes.h>
#include <string.h>

static void print_value(Value v) {
    if (IS_NULL(v)) {
        printf("null");
    } else if (IS_BOOL(v)) {
        printf(AS_BOOL(v) ? "true" : "false");
    } else if (IS_NUMBER(v)) {
        printf("%g", AS_NUMBER(v));
    } else if (IS_OBJ(v)) {
        if (IS_STRING(v)) {
            printf("\"%s\"", AS_CSTRING(v));
        } else {
            printf("<obj>");
        }
    } else {
        printf("<unknown>");
    }
}

static size_t simple_instruction(const char* name, size_t offset) {
    printf("%s\n", name);
    return offset + 1;
}

static size_t byte_instruction(const char* name, const Chunk* chunk, size_t offset) {
    if (offset + 1 >= (size_t)chunk->count) {
        printf("%-16s <truncated>\n", name);
        return (size_t)chunk->count;
    }
    uint8_t slot = chunk->code[offset + 1];
    printf("%-16s %4d\n", name, slot);
    return offset + 2;
}

static size_t constant_instruction(const char* name, const Chunk* chunk, size_t offset) {
    if (offset + 1 >= (size_t)chunk->count) {
        printf("%-16s <truncated>\n", name);
        return (size_t)chunk->count;
    }
    uint8_t constant = chunk->code[offset + 1];
    printf("%-16s %4d '", name, constant);
    print_value(consttable_get(chunk, constant));
    printf("'\n");
    return offset + 2;
}

static size_t constant_long_instruction(const char* name, const Chunk* chunk, size_t offset) {
    if (offset + 3 >= (size_t)chunk->count) {
        printf("%-16s <truncated>\n", name);
        return (size_t)chunk->count;
    }
    uint32_t constant = (uint32_t)chunk->code[offset + 1] |
                        ((uint32_t)chunk->code[offset + 2] << 8) |
                        ((uint32_t)chunk->code[offset + 3] << 16);
    printf("%-16s %4u '", name, constant);
    print_value(consttable_get(chunk, constant));
    printf("'\n");
    return offset + 4;
}

static size_t jump_instruction(const char* name, int sign, const Chunk* chunk, size_t offset) {
    if (offset + 2 >= (size_t)chunk->count) {
        printf("%-16s <truncated>\n", name);
        return (size_t)chunk->count;
    }
    uint16_t jump = (uint16_t)(chunk->code[offset + 1] << 8);
    jump |= chunk->code[offset + 2];
    printf("%-16s %4zu -> %zu\n", name, offset,
           offset + 3 + (sign < 0 ? -(size_t)jump : (size_t)jump));
    return offset + 3;
}

void disasm_chunk(const Chunk *chunk) {
    if (!chunk || !chunk->code || chunk->count <= 0) return;
    printf("== Disassembly ==\n");
    for (size_t offset = 0; offset < (size_t)chunk->count;) {
        printf("%04zu ", offset);
        if (offset > 0 && 
            (chunk->lines && chunk->lines[offset] == chunk->lines[offset - 1])) {
            printf("   | ");
        } else {
            if (chunk->lines) printf("%4d ", chunk->lines[offset]);
            else printf("   ? ");
        }

        uint8_t instruction = chunk->code[offset];
        switch (instruction) {
            case OP_CONSTANT:
                offset = constant_instruction("OP_CONSTANT", chunk, offset);
                break;
            case OP_CONSTANT_LONG:
                offset = constant_long_instruction("OP_CONSTANT_LONG", chunk, offset);
                break;
            case OP_NOP:
                offset = simple_instruction("OP_NOP", offset);
                break;
            case OP_NIL:
                offset = simple_instruction("OP_NIL", offset);
                break;
            case OP_TRUE:
                offset = simple_instruction("OP_TRUE", offset);
                break;
            case OP_FALSE:
                offset = simple_instruction("OP_FALSE", offset);
                break;
            case OP_POP:
                offset = simple_instruction("OP_POP", offset);
                break;
            case OP_DUP:
                offset = simple_instruction("OP_DUP", offset);
                break;
            case OP_BUILD_LIST:
                offset = byte_instruction("OP_BUILD_LIST", chunk, offset); 
                break;
            case OP_BUILD_MAP:
                offset = byte_instruction("OP_BUILD_MAP", chunk, offset);
                break;
            case OP_GET_INDEX:
                offset = simple_instruction("OP_GET_INDEX", offset);
                break;
            case OP_SET_INDEX:
                offset = simple_instruction("OP_SET_INDEX", offset);
                break;
            case OP_GET_LOCAL:
                offset = byte_instruction("OP_GET_LOCAL", chunk, offset);
                break;
            case OP_GET_LOCAL_0:
                offset = simple_instruction("OP_GET_LOCAL_0", offset);
                break;
            case OP_GET_LOCAL_1:
                offset = simple_instruction("OP_GET_LOCAL_1", offset);
                break;
            case OP_GET_LOCAL_2:
                offset = simple_instruction("OP_GET_LOCAL_2", offset);
                break;
            case OP_GET_LOCAL_3:
                offset = simple_instruction("OP_GET_LOCAL_3", offset);
                break;
            case OP_SET_LOCAL:
                offset = byte_instruction("OP_SET_LOCAL", chunk, offset);
                break;
            case OP_SET_LOCAL_0:
                offset = simple_instruction("OP_SET_LOCAL_0", offset);
                break;
            case OP_SET_LOCAL_1:
                offset = simple_instruction("OP_SET_LOCAL_1", offset);
                break;
            case OP_SET_LOCAL_2:
                offset = simple_instruction("OP_SET_LOCAL_2", offset);
                break;
            case OP_SET_LOCAL_3:
                offset = simple_instruction("OP_SET_LOCAL_3", offset);
                break;
            case OP_GET_GLOBAL:
                offset = constant_instruction("OP_GET_GLOBAL", chunk, offset);
                break;
            case OP_GET_GLOBAL_LONG:
                offset = constant_long_instruction("OP_GET_GLOBAL_LONG", chunk, offset);
                break;
            case OP_DEFINE_GLOBAL:
                offset = constant_instruction("OP_DEFINE_GLOBAL", chunk, offset);
                break;
            case OP_DEFINE_GLOBAL_LONG:
                offset = constant_long_instruction("OP_DEFINE_GLOBAL_LONG", chunk, offset);
                break;
            case OP_SET_GLOBAL:
                offset = constant_instruction("OP_SET_GLOBAL", chunk, offset);
                break;
            case OP_SET_GLOBAL_LONG:
                offset = constant_long_instruction("OP_SET_GLOBAL_LONG", chunk, offset);
                break;
            case OP_GET_UPVALUE:
                offset = byte_instruction("OP_GET_UPVALUE", chunk, offset);
                break;
            case OP_SET_UPVALUE:
                offset = byte_instruction("OP_SET_UPVALUE", chunk, offset);
                break;
            case OP_GET_PROPERTY:
                offset = constant_instruction("OP_GET_PROPERTY", chunk, offset);
                break;
            case OP_GET_PROPERTY_LONG:
                offset = constant_long_instruction("OP_GET_PROPERTY_LONG", chunk, offset);
                break;
            case OP_SET_PROPERTY:
                offset = constant_instruction("OP_SET_PROPERTY", chunk, offset);
                break;
            case OP_SET_PROPERTY_LONG:
                offset = constant_long_instruction("OP_SET_PROPERTY_LONG", chunk, offset);
                break;
            case OP_GET_SUPER:
                offset = constant_instruction("OP_GET_SUPER", chunk, offset);
                break;
            case OP_GET_SUPER_LONG:
                offset = constant_long_instruction("OP_GET_SUPER_LONG", chunk, offset);
                break;
            case OP_EQUAL:
                offset = simple_instruction("OP_EQUAL", offset);
                break;
            case OP_GREATER:
                offset = simple_instruction("OP_GREATER", offset);
                break;
            case OP_LESS:
                offset = simple_instruction("OP_LESS", offset);
                break;
            case OP_ADD:
                offset = simple_instruction("OP_ADD", offset);
                break;
            case OP_SUBTRACT:
                offset = simple_instruction("OP_SUBTRACT", offset);
                break;
            case OP_MULTIPLY:
                offset = simple_instruction("OP_MULTIPLY", offset);
                break;
            case OP_DIVIDE:
                offset = simple_instruction("OP_DIVIDE", offset);
                break;
            case OP_MODULO:
                offset = simple_instruction("OP_MODULO", offset);
                break;
            case OP_POWER:
                offset = simple_instruction("OP_POWER", offset);
                break;
            case OP_BIT_AND:
                offset = simple_instruction("OP_BIT_AND", offset);
                break;
            case OP_BIT_OR:
                offset = simple_instruction("OP_BIT_OR", offset);
                break;
            case OP_BIT_XOR:
                offset = simple_instruction("OP_BIT_XOR", offset);
                break;
            case OP_BIT_NOT:
                offset = simple_instruction("OP_BIT_NOT", offset);
                break;
            case OP_LEFT_SHIFT:
                offset = simple_instruction("OP_LEFT_SHIFT", offset);
                break;
            case OP_RIGHT_SHIFT:
                offset = simple_instruction("OP_RIGHT_SHIFT", offset);
                break;
            case OP_NOT:
                offset = simple_instruction("OP_NOT", offset);
                break;
            case OP_NEGATE:
                offset = simple_instruction("OP_NEGATE", offset);
                break;
            case OP_PRINT:
                offset = simple_instruction("OP_PRINT", offset);
                break;
            case OP_JUMP:
                offset = jump_instruction("OP_JUMP", 1, chunk, offset);
                break;
            case OP_JUMP_IF_FALSE:
                offset = jump_instruction("OP_JUMP_IF_FALSE", 1, chunk, offset);
                break;
            case OP_LOOP:
                offset = jump_instruction("OP_LOOP", -1, chunk, offset);
                break;
            case OP_CALL:
                offset = byte_instruction("OP_CALL", chunk, offset);
                break;
            case OP_INVOKE:
            case OP_SUPER_INVOKE: {
                const char* nm = (instruction == OP_INVOKE) ? "OP_INVOKE" : "OP_SUPER_INVOKE";
                if (offset + 2 >= (size_t)chunk->count) {
                    printf("%-16s <truncated>\n", nm);
                    offset = (size_t)chunk->count;
                    break;
                }
                offset = constant_instruction(nm, chunk, offset);
                printf("                %d args\n", chunk->code[offset]);
                offset++;
                break;
            }
            case OP_CLOSURE: {
                if (offset + 1 >= (size_t)chunk->count) {
                    printf("OP_CLOSURE <truncated>\n");
                    offset = (size_t)chunk->count;
                    break;
                }
            case OP_CLOSURE_LONG: {
                if (offset + 3 >= (size_t)chunk->count) {
                    printf("OP_CLOSURE_LONG <truncated>\n");
                    offset = (size_t)chunk->count;
                    break;
                }
                offset++;
                uint32_t constant = (uint32_t)chunk->code[offset] |
                                    ((uint32_t)chunk->code[offset + 1] << 8) |
                                    ((uint32_t)chunk->code[offset + 2] << 16);
                offset += 3;
                Value cval = consttable_get(chunk, constant);
                printf("%-16s %4u ", "OP_CLOSURE_LONG", constant);
                print_value(cval);
                printf("\n");
                if (IS_OBJ(cval) && IS_FUNCTION(cval)) {
                    ObjFunction* fn = AS_FUNCTION(cval);
                    for (int j = 0; j < fn->upvalueCount && offset + 1 < (size_t)chunk->count; j++) {
                        int isLocal = chunk->code[offset++];
                        int index = chunk->code[offset++];
                        printf("%04zu    |                     %s %d\n", offset - 2, isLocal ? "local" : "upvalue", index);
                    }
                }
                break;
            }
                offset++;
                uint8_t constant = chunk->code[offset++];
                Value cval = consttable_get(chunk, constant);
                printf("%-16s %4d ", "OP_CLOSURE", constant);
                print_value(cval);
                printf("\n");
                if (IS_OBJ(cval) && IS_FUNCTION(cval)) {
                    ObjFunction* fn = AS_FUNCTION(cval);
                    for (int j = 0; j < fn->upvalueCount && offset + 1 < (size_t)chunk->count; j++) {
                        int isLocal = chunk->code[offset++];
                        int index = chunk->code[offset++];
                        printf("%04zu    |                     %s %d\n", offset - 2, isLocal ? "local" : "upvalue", index);
                    }
                }
                break;
            }
            case OP_CLOSE_UPVALUE:
                offset = simple_instruction("OP_CLOSE_UPVALUE", offset);
                break;
            case OP_RETURN:
                offset = simple_instruction("OP_RETURN", offset);
                break;
            case OP_CLASS:
                offset = constant_instruction("OP_CLASS", chunk, offset);
                break;
            case OP_CLASS_LONG:
                offset = constant_long_instruction("OP_CLASS_LONG", chunk, offset);
                break;
            case OP_INHERIT:
                offset = simple_instruction("OP_INHERIT", offset);
                break;
            case OP_METHOD:
                offset = constant_instruction("OP_METHOD", chunk, offset);
                break;
            case OP_METHOD_LONG:
                offset = constant_long_instruction("OP_METHOD_LONG", chunk, offset);
                break;
            case OP_USE:
                offset = constant_instruction("OP_USE", chunk, offset);
                break;
            case OP_USE_LONG:
                offset = constant_long_instruction("OP_USE_LONG", chunk, offset);
                break;
            case OP_TRY:
                offset = jump_instruction("OP_TRY", 1, chunk, offset);
                break;
            case OP_CATCH:
                offset = simple_instruction("OP_CATCH", offset);
                break;
            case OP_THROW:
                offset = simple_instruction("OP_THROW", offset);
            case OP_ACTOR_SEND:
                offset = simple_instruction("OP_ACTOR_SEND", offset);
                break;
            case OP_ACTOR_REQUEST:
                offset = simple_instruction("OP_ACTOR_REQUEST", offset);
                break;
            case OP_END_TRY:
                offset = simple_instruction("OP_END_TRY", offset);
                break;
            case OP_CONTEXT:
                offset = constant_instruction("OP_CONTEXT", chunk, offset);
                break;
            case OP_CONTEXT_LONG:
                offset = constant_long_instruction("OP_CONTEXT_LONG", chunk, offset);
                break;
            case OP_LAYER:
                offset = constant_instruction("OP_LAYER", chunk, offset);
                break;
            case OP_LAYER_LONG:
                offset = constant_long_instruction("OP_LAYER_LONG", chunk, offset);
                break;
            case OP_ACTIVATE:
                offset = simple_instruction("OP_ACTIVATE", offset);
                break;
            case OP_END_ACTIVATE:
                offset = simple_instruction("OP_END_ACTIVATE", offset);
                break;
            case OP_INTERFACE:
                offset = constant_instruction("OP_INTERFACE", chunk, offset);
                break;
            case OP_INTERFACE_LONG:
                offset = constant_long_instruction("OP_INTERFACE_LONG", chunk, offset);
                break;
            case OP_TRAIT:
                offset = constant_instruction("OP_TRAIT", chunk, offset);
                break;
            case OP_TRAIT_LONG:
                offset = constant_long_instruction("OP_TRAIT_LONG", chunk, offset);
                break;
            case OP_IMPLEMENT:
                offset = simple_instruction("OP_IMPLEMENT", offset);
                break;
            case OP_INTENT:
                if (offset + 5 >= (size_t)chunk->count) {
                    printf("%-16s <truncated>\n", "OP_INTENT");
                    offset = (size_t)chunk->count;
                } else {
                    printf("%-16s %4d\n", "OP_INTENT", chunk->code[offset + 1]);
                    offset += 6;
                }
                break;
            case OP_INTENT_LONG:
                if (offset + 7 >= (size_t)chunk->count) {
                    printf("%-16s <truncated>\n", "OP_INTENT_LONG");
                    offset = (size_t)chunk->count;
                } else {
                    uint32_t cidx = (uint32_t)chunk->code[offset + 1] |
                                    ((uint32_t)chunk->code[offset + 2] << 8) |
                                    ((uint32_t)chunk->code[offset + 3] << 16);
                    printf("%-16s %4u\n", "OP_INTENT_LONG", cidx);
                    offset += 8;
                }
                break;
            case OP_RESOLVER: {
                if (offset + 9 >= (size_t)chunk->count) {
                    printf("%-16s <truncated>\n", "OP_RESOLVER");
                    offset = (size_t)chunk->count;
                } else {
                    uint32_t patCount = (uint32_t)chunk->code[offset + 6] |
                        ((uint32_t)chunk->code[offset + 7] << 8) |
                        ((uint32_t)chunk->code[offset + 8] << 16) |
                        ((uint32_t)chunk->code[offset + 9] << 24);
                    printf("%-16s %4d patterns=%u\n", "OP_RESOLVER",
                           chunk->code[offset + 1], patCount);
                    offset += 10 + (size_t)patCount * 4;
                    if (offset > (size_t)chunk->count) offset = (size_t)chunk->count;
                }
                break;
            }
            case OP_RESOLVER_LONG: {
                if (offset + 11 >= (size_t)chunk->count) {
                    printf("%-16s <truncated>\n", "OP_RESOLVER_LONG");
                    offset = (size_t)chunk->count;
                } else {
                    uint32_t nameIdx = (uint32_t)chunk->code[offset + 1] |
                                       ((uint32_t)chunk->code[offset + 2] << 8) |
                                       ((uint32_t)chunk->code[offset + 3] << 16);
                    uint32_t patCount = (uint32_t)chunk->code[offset + 8] |
                        ((uint32_t)chunk->code[offset + 9] << 8) |
                        ((uint32_t)chunk->code[offset + 10] << 16) |
                        ((uint32_t)chunk->code[offset + 11] << 24);
                    printf("%-16s %4u patterns=%u\n", "OP_RESOLVER_LONG",
                           nameIdx, patCount);
                    offset += 12 + (size_t)patCount * 4;
                    if (offset > (size_t)chunk->count) offset = (size_t)chunk->count;
                }
                break;
            }
            case OP_MAKE_FOREIGN:
                offset = simple_instruction("OP_MAKE_FOREIGN", offset);
                break;
            case OP_MAT_MUL:
                offset = simple_instruction("OP_MAT_MUL", offset);
                break;
            case OP_MAKE_TENSOR: {
                if (offset + 5 >= (size_t)chunk->count) {
                    printf("OP_MAKE_TENSOR <truncated>\n");
                    offset = (size_t)chunk->count;
                } else {
                    size_t dims = chunk->code[offset + 1];
                    printf("%-16s dims=%zu\n", "OP_MAKE_TENSOR", dims);
                    size_t next = offset + 6 + dims * 4;
                    offset = next <= (size_t)chunk->count ? next : (size_t)chunk->count;
                }
                break;
            }
            case OP_UNWRAP:
                offset = simple_instruction("OP_UNWRAP", offset);
                break;
            case OP_LESS_EQUAL:
                offset = simple_instruction("OP_LESS_EQUAL", offset);
                break;
            case OP_GREATER_EQUAL:
                offset = simple_instruction("OP_GREATER_EQUAL", offset);
                break;
            case OP_NOT_EQUAL:
                offset = simple_instruction("OP_NOT_EQUAL", offset);
                break;
            case OP_POP_JUMP_IF_FALSE:
                offset = jump_instruction("OP_POP_JUMP_IF_FALSE", 1, chunk, offset);
                break;
            case OP_JUMP_IF_NIL:
                offset = jump_instruction("OP_JUMP_IF_NIL", 1, chunk, offset);
                break;
            case OP_JUMP_IF_NOT_NIL:
                offset = jump_instruction("OP_JUMP_IF_NOT_NIL", 1, chunk, offset);
                break;
            case OP_CALL_SELF:
                offset = byte_instruction("OP_CALL_SELF", chunk, offset);
                break;
            case OP_INC_LOCAL:
                offset = byte_instruction("OP_INC_LOCAL", chunk, offset);
                break;
            case OP_DEC_LOCAL:
                offset = byte_instruction("OP_DEC_LOCAL", chunk, offset);
                break;
            case OP_HALT:
                offset = simple_instruction("OP_HALT", offset);
                break;
            default:
                printf("Unknown opcode %d\n", instruction);
                offset++;
                break;
        }
    }
}
