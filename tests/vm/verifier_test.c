// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.
// --------------------------------------------------

/* verifier_test.c
 * Unit tests for the bytecode verifier (src/vm/verifier.c).
 *
 * Covers acceptance of well-formed chunks and rejection of malformed
 * ones: stack underflow, bad constant indices, jumps into operand
 * bytes, inconsistent depths at merge points, truncated operands,
 * unknown opcodes, hostile tensor operands, bad closure constants,
 * and invalid nested function chunks.
 *
 * Build (from repo root, after `make`):
 *   gcc -Iinclude -Isrc -Isrc/pxcf/include -Isrc/pxcf/src \
 *       -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE \
 *       tests/vm/verifier_test.c \
 *       $(find build/obj -name '*.o' ! -name 'main.o') -lm -o /tmp/verifier_test
 * Also wired into tests/CMakeLists.txt when CMake is available.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bytecode.h"
#include "object.h"
#include "value.h"
#include "vm.h"

extern VM vm; /* global VM backing copyString for LONG-operand cases */

static int testsRun = 0;
static int testsFailed = 0;

static void expect(const char* name, bool condition) {
    testsRun++;
    if (condition) {
        printf("ok   - %s\n", name);
    } else {
        testsFailed++;
        printf("FAIL - %s\n", name);
    }
}

/* Build a chunk from raw bytes + constants. Caller frees with freeChunk. */
static void makeChunk(Chunk* chunk, const uint8_t* code, int count,
                      const Value* constants, int constCount) {
    initChunk(chunk);
    for (int i = 0; i < count; i++) writeChunk(chunk, code[i], 1);
    for (int i = 0; i < constCount; i++) writeValueArray(&chunk->constants, constants[i]);
}

static bool verifies(const uint8_t* code, int count, const Value* constants, int constCount) {
    Chunk chunk;
    makeChunk(&chunk, code, count, constants, constCount);
    bool ok = verifyChunk(&chunk, "verifier_test");
    freeChunk(&chunk);
    return ok;
}

int main(void) {
    printf("verifier_test: bytecode verifier unit tests\n");
    initVM(&vm);

    /* --- Well-formed chunks must be accepted --- */
    {
        uint8_t code[] = {OP_NIL, OP_RETURN};
        expect("minimal NIL;RETURN accepted", verifies(code, (int)sizeof(code), NULL, 0));
    }
    {
        Value constants[] = {NUMBER_VAL(42.0)};
        uint8_t code[] = {OP_CONSTANT, 0, OP_POP, OP_NIL, OP_RETURN};
        expect("constant push/pop accepted", verifies(code, (int)sizeof(code), constants, 1));
    }
    {
        /* Loop with consistent depth:
         *   L0: OP_NIL            depth 0->1
         *       OP_POP            depth 1->0
         *       OP_LOOP -> L0     depth 0
         * (unreachable RETURN follows for chunk termination) */
        uint8_t code[] = {OP_NIL, OP_POP, OP_LOOP, 0, 5, OP_NIL, OP_RETURN};
        /* OP_LOOP at 2: operands at 3..4, next ip=5, offset 5 -> target 0 */
        expect("consistent loop accepted", verifies(code, (int)sizeof(code), NULL, 0));
    }
    {
        /* if/else merge with consistent depth:
         *   OP_TRUE                 0->1
         *   OP_JUMP_IF_FALSE -> L   peek, depth 1 both paths
         *   OP_POP                  1->0
         *   OP_NIL                  0->1
         *   OP_JUMP -> E            depth 1
         *   L: OP_POP               1->0
         *      OP_FALSE             0->1
         *   E: OP_RETURN            1 */
        uint8_t code[] = {
            OP_TRUE,                    /* 0 */
            OP_JUMP_IF_FALSE, 0, 6,     /* 1..3 -> target 1+3+6=10 */
            OP_POP,                     /* 4 */
            OP_NIL,                     /* 5 */
            OP_JUMP, 0, 3,              /* 6..8 -> target 6+3+3=12 */
            OP_NOP,                     /* 9 padding (unreachable) */
            OP_POP,                     /* 10 */
            OP_FALSE,                   /* 11 */
            OP_RETURN                   /* 12 */
        };
        /* Byte 9 is padding after the OP_JUMP (unreachable in the true
         * path, but part of the linear decode, so it must decode as a
         * valid instruction: OP_NOP). */
        expect("branch merge with consistent depth accepted",
               verifies(code, (int)sizeof(code), NULL, 0));
    }

    /* --- Malformed chunks must be rejected --- */
    {
        uint8_t code[] = {OP_POP, OP_NIL, OP_RETURN};
        expect("stack underflow on OP_POP rejected",
               !verifies(code, (int)sizeof(code), NULL, 0));
    }
    {
        Value constants[] = {NUMBER_VAL(1.0)};
        uint8_t code[] = {OP_CONSTANT, 5, OP_RETURN};
        expect("constant index out of bounds rejected",
               !verifies(code, (int)sizeof(code), constants, 1));
    }
    {
        uint8_t code[] = {OP_CONSTANT}; /* operand missing */
        expect("truncated operand rejected", !verifies(code, (int)sizeof(code), NULL, 0));
    }
    {
        uint8_t code[] = {0xAB, OP_NIL, OP_RETURN};
        expect("unknown opcode rejected", !verifies(code, (int)sizeof(code), NULL, 0));
    }
    {
        /* OP_JUMP into the middle of the jump's own operands. */
        uint8_t code[] = {OP_JUMP, 0xFF, 0xFD, OP_RETURN};
        /* target = 0+3+0xFFFD -> out of range */
        expect("jump out of bounds rejected", !verifies(code, (int)sizeof(code), NULL, 0));
    }
    {
        /* OP_JUMP_IF_FALSE landing on an operand byte:
         *   0: OP_TRUE
         *   1: OP_JUMP_IF_FALSE, 0, 1   -> target 1+3+1 = 5
         *   4: OP_CONSTANT, 9           (byte 5 is the operand 9 = OP_JUMP opcode value... use OP_NIL=3 to be a valid opcode byte but misaligned)
         * Craft: constants has 10 entries so OP_CONSTANT 9 itself is fine;
         * the jump target 5 is its operand byte -> must reject. */
        Value constants[10];
        for (int i = 0; i < 10; i++) constants[i] = NUMBER_VAL((double)i);
        uint8_t code[] = {OP_TRUE, OP_JUMP_IF_FALSE, 0, 1, OP_CONSTANT, 9, OP_RETURN};
        expect("jump into operand byte rejected",
               !verifies(code, (int)sizeof(code), constants, 10));
    }
    {
        /* Inconsistent depth at merge:
         *   OP_TRUE                  0->1
         *   OP_JUMP_IF_FALSE -> L    depth 1 at L
         *   OP_NIL                   1->2
         *   OP_JUMP -> E             depth 2 at E
         *   L: OP_POP                1->0
         *   E: OP_RETURN             needs 1; depths 2 vs 0 disagree -> reject */
        uint8_t code[] = {
            OP_TRUE,                    /* 0 */
            OP_JUMP_IF_FALSE, 0, 4,     /* 1..3 -> 8 */
            OP_NIL,                     /* 4 */
            OP_JUMP, 0, 2,              /* 5..7 -> 10 */
            OP_POP,                     /* 8 */
            OP_NOP,                     /* 9 (padding, unreachable) */
            OP_RETURN                   /* 10 */
        };
        expect("inconsistent merge depth rejected",
               !verifies(code, (int)sizeof(code), NULL, 0));
    }
    {
        /* Loop that grows the stack every iteration:
         *   L0: OP_NIL (0->1)
         *       OP_LOOP -> L0 with depth 1 != 0 -> reject */
        uint8_t code[] = {OP_NIL, OP_LOOP, 0, 4, OP_NIL, OP_RETURN};
        expect("loop stack growth rejected", !verifies(code, (int)sizeof(code), NULL, 0));
    }
    {
        /* Falls off the end without RETURN/HALT. */
        uint8_t code[] = {OP_NIL, OP_POP};
        expect("falling off chunk end rejected",
               !verifies(code, (int)sizeof(code), NULL, 0));
    }
    {
        /* OP_CLOSURE referencing a non-function constant. */
        Value constants[] = {NUMBER_VAL(3.0)};
        uint8_t code[] = {OP_CLOSURE, 0, OP_RETURN};
        expect("OP_CLOSURE on non-function constant rejected",
               !verifies(code, (int)sizeof(code), constants, 1));
    }
    {
        /* OP_MAKE_TENSOR with an absurd dimension (VM limit is 1e6). */
        uint8_t code[] = {
            OP_MAKE_TENSOR, 1,
            0, 0, 0, 0,          /* elementCount = 0 */
            0x40, 0x42, 0x0F, 0x00, /* dim = 0x000F4240 = 1,000,000... use bigger below */
            OP_NIL, OP_RETURN
        };
        code[6] = 0xFF; code[7] = 0xFF; code[8] = 0xFF; code[9] = 0x00; /* 16,777,215 */
        expect("oversized tensor dimension rejected",
               !verifies(code, (int)sizeof(code), NULL, 0));
    }
    {
        /* OP_CALL with argc=2 but only the callee on the stack. */
        uint8_t code[] = {OP_NIL, OP_CALL, 2, OP_RETURN};
        expect("OP_CALL stack underflow rejected",
               !verifies(code, (int)sizeof(code), NULL, 0));
    }
    {
        /* Nested function constant whose own chunk is malformed
         * (stack underflow) must be rejected via recursion. */
        ObjFunction* bad = (ObjFunction*)calloc(1, sizeof(ObjFunction));
        bad->obj.type = OBJ_FUNCTION;
        bad->arity = 0;
        bad->upvalueCount = 0;
        initChunk(&bad->chunk);
        writeChunk(&bad->chunk, OP_POP, 1);
        writeChunk(&bad->chunk, OP_RETURN, 1);

        Value constants[] = {OBJ_VAL(bad)};
        uint8_t code[] = {OP_CLOSURE, 0, OP_POP, OP_NIL, OP_RETURN};
        expect("malformed nested function chunk rejected",
               !verifies(code, (int)sizeof(code), constants, 1));
        freeChunk(&bad->chunk);
        free(bad);
    }
    {
        /* OP_RESOLVER layout: OP_RESOLVER, nameConst(1), targetConst(4 LE).
         * With a non-string name constant and target 99 (pool size 1),
         * verification must reject. (copyString would need the global VM,
         * so a number constant stands in: the string type check rejects.) */
        Chunk chunk;
        initChunk(&chunk);
        writeChunk(&chunk, OP_RESOLVER, 1);
        writeChunk(&chunk, 0, 1);
        writeChunk(&chunk, 99, 1);
        writeChunk(&chunk, 0, 1);
        writeChunk(&chunk, 0, 1);
        writeChunk(&chunk, 0, 1);
        writeChunk(&chunk, OP_NIL, 1);
        writeChunk(&chunk, OP_RETURN, 1);
        writeValueArray(&chunk.constants, NUMBER_VAL(1.0));
        expect("OP_RESOLVER bad target constant rejected", !verifyChunk(&chunk, "verifier_test"));
        freeChunk(&chunk);
    }


    /* --- Long-form constant operands (24-bit pool indices) --- */
    {
        Value constants[301];
        for (int i = 0; i < 301; i++) {
            char buf[16];
            snprintf(buf, sizeof(buf), "k%d", i);
            constants[i] = OBJ_VAL(copyString(buf, (int)strlen(buf)));
        }
        /* index 300 little-endian: 44 | 1<<8 | 0<<16 */
        uint8_t code[] = {OP_GET_GLOBAL_LONG, 44, 1, 0, OP_POP, OP_NIL, OP_RETURN};
        expect("OP_GET_GLOBAL_LONG index 300 accepted",
               verifies(code, (int)sizeof(code), constants, 301));
    }
    {
        Value constants[] = {NUMBER_VAL(1.0), NUMBER_VAL(2.0)};
        uint8_t code[] = {OP_GET_GLOBAL_LONG, 44, 1, 0, OP_POP, OP_NIL, OP_RETURN};
        expect("OP_GET_GLOBAL_LONG out-of-range index rejected",
               !verifies(code, (int)sizeof(code), constants, 2));
    }
    {
        Value constants[301];
        for (int i = 0; i < 301; i++) constants[i] = NUMBER_VAL((double)i);
        uint8_t code[] = {OP_GET_GLOBAL_LONG, 44, 1, 0, OP_POP, OP_NIL, OP_RETURN};
        expect("OP_GET_GLOBAL_LONG non-string constant rejected",
               !verifies(code, (int)sizeof(code), constants, 301));
    }
    {
        uint8_t code[] = {OP_GET_GLOBAL_LONG, 44, 1};
        expect("OP_GET_GLOBAL_LONG truncated operand rejected",
               !verifies(code, (int)sizeof(code), NULL, 0));
    }
    {
        Value constants[301];
        for (int i = 0; i < 301; i++) {
            char buf[16];
            snprintf(buf, sizeof(buf), "g%d", i);
            constants[i] = OBJ_VAL(copyString(buf, (int)strlen(buf)));
        }
        uint8_t code[] = {OP_NIL, OP_DEFINE_GLOBAL_LONG, 44, 1, 0, OP_NIL, OP_RETURN};
        expect("OP_DEFINE_GLOBAL_LONG index 300 accepted",
               verifies(code, (int)sizeof(code), constants, 301));
    }
    {
        /* Function constant at index 300 with a well-formed body. */
        ObjFunction* fn = (ObjFunction*)calloc(1, sizeof(ObjFunction));
        fn->obj.type = OBJ_FUNCTION;
        fn->arity = 0;
        fn->upvalueCount = 0;
        initChunk(&fn->chunk);
        writeChunk(&fn->chunk, OP_NIL, 1);
        writeChunk(&fn->chunk, OP_RETURN, 1);
        Value constants[301];
        for (int i = 0; i < 300; i++) constants[i] = NUMBER_VAL((double)i);
        constants[300] = OBJ_VAL(fn);
        uint8_t code[] = {OP_CLOSURE_LONG, 44, 1, 0, OP_POP, OP_NIL, OP_RETURN};
        expect("OP_CLOSURE_LONG index 300 accepted",
               verifies(code, (int)sizeof(code), constants, 301));
        freeChunk(&fn->chunk);
        free(fn);
    }
    {
        Value constants[301];
        for (int i = 0; i < 301; i++) constants[i] = NUMBER_VAL((double)i);
        uint8_t code[] = {OP_CLOSURE_LONG, 44, 1, 0, OP_POP, OP_NIL, OP_RETURN};
        expect("OP_CLOSURE_LONG non-function constant rejected",
               !verifies(code, (int)sizeof(code), constants, 301));
    }
    {
        /* OP_RESOLVER_LONG layout: name idx 300 (3 LE bytes), target
         * idx 299 (4 LE bytes), zero patterns. OP_NIL supplies the
         * handler placeholder the instruction pops. */
        Value constants[301];
        for (int i = 0; i < 301; i++) {
            char buf[16];
            snprintf(buf, sizeof(buf), "r%d", i);
            constants[i] = OBJ_VAL(copyString(buf, (int)strlen(buf)));
        }
        uint8_t code[] = {OP_NIL,
                          OP_RESOLVER_LONG, 44, 1, 0,
                          43, 1, 0, 0,
                          0, 0, 0, 0,
                          OP_POP, OP_NIL, OP_RETURN};
        expect("OP_RESOLVER_LONG layout accepted",
               verifies(code, (int)sizeof(code), constants, 301));
    }

    freeVM(&vm);

    printf("verifier_test: %d run, %d failed\n", testsRun, testsFailed);
    return testsFailed == 0 ? 0 : 1;
}
