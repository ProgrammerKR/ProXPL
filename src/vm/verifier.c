// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.
// --------------------------------------------------

/*
 * ProXPL Bytecode Verifier
 * -------------------------
 * Recovered from PR #27 (abdulboyprogramming-arch, "feat: comprehensive
 * runtime, stdlib, security, and CI improvements", closed unmerged) and
 * reworked for the 1.6.x opcode set.
 *
 * The PR #27 verifier walked the instruction stream once, tracking a
 * single linear stack depth. That produces false rejects on valid code:
 * operand-stack depth is a property of the control-flow graph, and every
 * branch/loop merge must agree on the depth at the join point. This
 * implementation therefore performs:
 *
 *   1. A decode pass over the whole chunk that validates opcode legality,
 *      operand truncation, constant-pool indices (and, where the VM casts
 *      without checking, constant types), jump-target alignment to
 *      instruction boundaries, tensor operand sanity, and exception
 *      handler ranges.
 *
 *   2. A dataflow pass that propagates the operand-stack depth from the
 *      entry point (depth 0) along every edge -- fallthrough, jumps,
 *      loops, and exception-handler entries -- rejecting underflow
 *      (an instruction popping more values than are present) and
 *      inconsistent depths at merge points.
 *
 * Verification recurses into function constants so nested closures are
 * checked too. Set the environment variable PROXPL_NO_VERIFY=1 to bypass
 * verification (escape hatch for debugging the verifier itself); normal
 * execution always verifies.
 *
 * Stack-effect model: depth counts values pushed above the frame's local
 * slots. At function entry the depth is 0. GET_LOCAL/SET_LOCAL use slot
 * addressing and do not consume locals from this depth: a value being
 * assigned is a temporary (SET_LOCAL peeks), and a local's initializer
 * remains on the stack as its slot until scope exit pops it, which the
 * compiler emits explicitly.
 */

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../include/bytecode.h"
#include "../../include/object.h"
#include "../../include/value.h"
#include "../../include/vm.h"

/* ------------------------------------------------------------------ */
/* Small growable set of visited functions (cycle-safe recursion).     */
/* ------------------------------------------------------------------ */

typedef struct {
    ObjFunction** items;
    int count;
    int capacity;
} FunctionSet;

static bool functionSetContains(FunctionSet* set, ObjFunction* fn) {
    for (int i = 0; i < set->count; i++) {
        if (set->items[i] == fn) return true;
    }
    return false;
}

static bool functionSetAdd(FunctionSet* set, ObjFunction* fn) {
    if (set->count == set->capacity) {
        int newCap = set->capacity < 8 ? 8 : set->capacity * 2;
        ObjFunction** grown =
            (ObjFunction**)realloc(set->items, sizeof(ObjFunction*) * (size_t)newCap);
        if (!grown) return false;
        set->items = grown;
        set->capacity = newCap;
    }
    set->items[set->count++] = fn;
    return true;
}

/* ------------------------------------------------------------------ */
/* Verifier state                                                      */
/* ------------------------------------------------------------------ */

#define VERIFY_MAX_NESTING 128

typedef struct {
    Chunk* chunk;
    const char* sourceName;
    const char* errorMessage;
    int errorOffset;

    /* Per-offset decode results (indexed by instruction offset). */
    uint8_t* isBoundary;   /* offset starts an instruction          */
    int* instrLen;         /* total byte length of instruction      */
    int* minRequired;      /* operand-stack values needed on entry  */
    int* netDelta;         /* depth change across the instruction   */
    int* jumpTarget;       /* absolute target offset, or -1         */
    bool* terminates;      /* no fallthrough successor              */

    /* Dataflow results. */
    int* depth;            /* known stack depth at offset           */
    uint8_t* depthKnown;
} Verifier;

static bool fail(Verifier* v, const char* message, int offset) {
    if (v->errorMessage == NULL) {
        v->errorMessage = message;
        v->errorOffset = offset;
    }
    return false;
}

static uint32_t readU32LE(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

/* Constant-index validation. When typeCheckString is true the constant
 * must be an ObjString (the VM's READ_STRING casts without checking). */
static bool checkConstant(Verifier* v, int ip, uint32_t index, bool typeCheckString) {
    if (index >= (uint32_t)v->chunk->constants.count) {
        return fail(v, "constant index out of bounds", ip);
    }
    if (typeCheckString &&
        !IS_STRING(v->chunk->constants.values[index])) {
        return fail(v, "string operand does not reference a string constant", ip);
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Decode pass                                                         */
/* ------------------------------------------------------------------ */

/* Decode the instruction at ip. On success fills minRequired/netDelta/
 * jumpTarget/terminates for ip and returns the total instruction length
 * (> 0). Returns -1 after recording an error. */
static int decodeInstruction(Verifier* v, int ip) {
    Chunk* chunk = v->chunk;
    const uint8_t* code = chunk->code;
    const int count = chunk->count;
    const uint8_t op = code[ip];

    v->jumpTarget[ip] = -1;
    v->terminates[ip] = false;
    v->minRequired[ip] = 0;
    v->netDelta[ip] = 0;

    /* Helpers as macros keep the table readable. NEED(n) ensures that
     * ip + n (total length including opcode) stays inside the chunk. */
#define NEED(total)                                                          \
    do {                                                                     \
        if (ip + (total) > count) {                                          \
            fail(v, "instruction operands truncated at end of chunk", ip);   \
            return -1;                                                       \
        }                                                                    \
    } while (0)
#define CONST_BYTE(offset, isString)                                         \
    checkConstant(v, ip, code[ip + (offset)], (isString))
#define SHORT_JUMP() (((int)code[ip + 1] << 8) | (int)code[ip + 2])

    switch (op) {
        case OP_CONSTANT: {
            NEED(2);
            if (!CONST_BYTE(1, false)) return -1;
            v->netDelta[ip] = 1;
            return 2;
        }
        case OP_CONSTANT_LONG: {
            NEED(4);
            uint32_t idx = (uint32_t)code[ip + 1] | ((uint32_t)code[ip + 2] << 8) |
                           ((uint32_t)code[ip + 3] << 16);
            if (!checkConstant(v, ip, idx, false)) return -1;
            v->netDelta[ip] = 1;
            return 4;
        }
        case OP_NOP:
            return 1;
        case OP_NIL:
        case OP_TRUE:
        case OP_FALSE:
            v->netDelta[ip] = 1;
            return 1;
        case OP_POP:
            v->minRequired[ip] = 1;
            v->netDelta[ip] = -1;
            return 1;
        case OP_DUP:
            v->minRequired[ip] = 1;
            v->netDelta[ip] = 1;
            return 1;

        case OP_BUILD_LIST: {
            NEED(2);
            int n = code[ip + 1];
            v->minRequired[ip] = n;
            v->netDelta[ip] = 1 - n;
            return 2;
        }
        case OP_BUILD_MAP: {
            NEED(2);
            int n = code[ip + 1];
            v->minRequired[ip] = 2 * n;
            v->netDelta[ip] = 1 - 2 * n;
            return 2;
        }
        case OP_GET_INDEX:
            v->minRequired[ip] = 2;
            v->netDelta[ip] = -1;
            return 1;
        case OP_SET_INDEX:
            v->minRequired[ip] = 3;
            v->netDelta[ip] = -2;
            return 1;

        case OP_GET_LOCAL:
            NEED(2);
            v->netDelta[ip] = 1;
            return 2;
        case OP_GET_LOCAL_0:
        case OP_GET_LOCAL_1:
        case OP_GET_LOCAL_2:
        case OP_GET_LOCAL_3:
            v->netDelta[ip] = 1;
            return 1;
        case OP_SET_LOCAL:
            NEED(2);
            v->minRequired[ip] = 1; /* peeks at the value being stored */
            return 2;
        case OP_SET_LOCAL_0:
        case OP_SET_LOCAL_1:
        case OP_SET_LOCAL_2:
        case OP_SET_LOCAL_3:
            v->minRequired[ip] = 1;
            return 1;
        case OP_INC_LOCAL:
        case OP_DEC_LOCAL:
            NEED(2);
            v->netDelta[ip] = 1; /* pushes the updated slot value */
            return 2;

        case OP_GET_GLOBAL:
            NEED(2);
            if (!CONST_BYTE(1, true)) return -1;
            v->netDelta[ip] = 1;
            return 2;
        case OP_GET_GLOBAL_LONG: {
            NEED(4);
            uint32_t idx = (uint32_t)code[ip + 1] | ((uint32_t)code[ip + 2] << 8) |
                           ((uint32_t)code[ip + 3] << 16);
            if (!checkConstant(v, ip, idx, true)) return -1;
            v->netDelta[ip] = 1;
            return 4;
        }
        case OP_DEFINE_GLOBAL:
            NEED(2);
            if (!CONST_BYTE(1, true)) return -1;
            v->minRequired[ip] = 1;
            v->netDelta[ip] = -1;
            return 2;
        case OP_DEFINE_GLOBAL_LONG: {
            NEED(4);
            uint32_t idx = (uint32_t)code[ip + 1] | ((uint32_t)code[ip + 2] << 8) |
                           ((uint32_t)code[ip + 3] << 16);
            if (!checkConstant(v, ip, idx, true)) return -1;
            v->minRequired[ip] = 1;
            v->netDelta[ip] = -1;
            return 4;
        }
        case OP_SET_GLOBAL:
            NEED(2);
            if (!CONST_BYTE(1, true)) return -1;
            v->minRequired[ip] = 1;
            return 2;
        case OP_SET_GLOBAL_LONG: {
            NEED(4);
            uint32_t idx = (uint32_t)code[ip + 1] | ((uint32_t)code[ip + 2] << 8) |
                           ((uint32_t)code[ip + 3] << 16);
            if (!checkConstant(v, ip, idx, true)) return -1;
            v->minRequired[ip] = 1;
            return 4;
        }
        case OP_GET_UPVALUE:
            NEED(2);
            v->netDelta[ip] = 1;
            return 2;
        case OP_SET_UPVALUE:
            NEED(2);
            v->minRequired[ip] = 1;
            return 2;

        case OP_GET_PROPERTY:
            NEED(2);
            if (!CONST_BYTE(1, true)) return -1;
            v->minRequired[ip] = 1; /* replaces receiver in place */
            return 2;
        case OP_GET_PROPERTY_LONG: {
            NEED(4);
            uint32_t idx = (uint32_t)code[ip + 1] | ((uint32_t)code[ip + 2] << 8) |
                           ((uint32_t)code[ip + 3] << 16);
            if (!checkConstant(v, ip, idx, true)) return -1;
            v->minRequired[ip] = 1; /* replaces receiver in place */
            return 4;
        }
        case OP_SET_PROPERTY:
            NEED(2);
            if (!CONST_BYTE(1, true)) return -1;
            v->minRequired[ip] = 2;
            v->netDelta[ip] = -1;
            return 2;
        case OP_SET_PROPERTY_LONG: {
            NEED(4);
            uint32_t idx = (uint32_t)code[ip + 1] | ((uint32_t)code[ip + 2] << 8) |
                           ((uint32_t)code[ip + 3] << 16);
            if (!checkConstant(v, ip, idx, true)) return -1;
            v->minRequired[ip] = 2;
            v->netDelta[ip] = -1;
            return 4;
        }
        case OP_GET_SUPER:
            NEED(2);
            if (!CONST_BYTE(1, true)) return -1;
            v->minRequired[ip] = 2; /* this + superclass */
            v->netDelta[ip] = -1;
            return 2;
        case OP_GET_SUPER_LONG: {
            NEED(4);
            uint32_t idx = (uint32_t)code[ip + 1] | ((uint32_t)code[ip + 2] << 8) |
                           ((uint32_t)code[ip + 3] << 16);
            if (!checkConstant(v, ip, idx, true)) return -1;
            v->minRequired[ip] = 2; /* this + superclass */
            v->netDelta[ip] = -1;
            return 4;
        }

        case OP_EQUAL:
        case OP_NOT_EQUAL:
        case OP_GREATER:
        case OP_GREATER_EQUAL:
        case OP_LESS:
        case OP_LESS_EQUAL:
        case OP_ADD:
        case OP_SUBTRACT:
        case OP_MULTIPLY:
        case OP_DIVIDE:
        case OP_MODULO:
        case OP_POWER:
        case OP_BIT_AND:
        case OP_BIT_OR:
        case OP_BIT_XOR:
        case OP_LEFT_SHIFT:
        case OP_RIGHT_SHIFT:
        case OP_MAT_MUL:
            v->minRequired[ip] = 2;
            v->netDelta[ip] = -1;
            return 1;
        case OP_BIT_NOT:
        case OP_NOT:
        case OP_NEGATE:
            v->minRequired[ip] = 1; /* in-place on top of stack */
            return 1;
        case OP_PRINT:
            v->minRequired[ip] = 1;
            v->netDelta[ip] = -1;
            return 1;

        case OP_JUMP: {
            NEED(3);
            v->jumpTarget[ip] = ip + 3 + SHORT_JUMP();
            v->terminates[ip] = true; /* no fallthrough */
            return 3;
        }
        case OP_JUMP_IF_FALSE: {
            NEED(3);
            v->jumpTarget[ip] = ip + 3 + SHORT_JUMP();
            v->minRequired[ip] = 1; /* peeks at condition */
            return 3;
        }
        case OP_POP_JUMP_IF_FALSE: {
            NEED(3);
            v->jumpTarget[ip] = ip + 3 + SHORT_JUMP();
            v->minRequired[ip] = 1;
            v->netDelta[ip] = -1;
            return 3;
        }
        case OP_JUMP_IF_NIL:
        case OP_JUMP_IF_NOT_NIL: {
            NEED(3);
            v->jumpTarget[ip] = ip + 3 + SHORT_JUMP();
            v->minRequired[ip] = 1;
            v->netDelta[ip] = -1; /* pops the tested value */
            return 3;
        }
        case OP_LOOP: {
            NEED(3);
            v->jumpTarget[ip] = ip + 3 - SHORT_JUMP();
            v->terminates[ip] = true;
            return 3;
        }

        case OP_CALL_SELF: {
            NEED(2);
            int argc = code[ip + 1];
            /* Receiver ("this") is local slot 0, not a temporary. */
            v->minRequired[ip] = argc;
            v->netDelta[ip] = -argc;
            return 2;
        }
        case OP_CALL: {
            NEED(2);
            int argc = code[ip + 1];
            v->minRequired[ip] = argc + 1;
            v->netDelta[ip] = -argc;
            return 2;
        }
        case OP_INVOKE: {
            NEED(3);
            if (!CONST_BYTE(1, true)) return -1;
            int argc = code[ip + 2];
            v->minRequired[ip] = argc + 1;
            v->netDelta[ip] = -argc;
            return 3;
        }
        case OP_SUPER_INVOKE: {
            NEED(3);
            if (!CONST_BYTE(1, true)) return -1;
            int argc = code[ip + 2];
            v->minRequired[ip] = argc + 2; /* + superclass slot */
            v->netDelta[ip] = -argc - 1;
            return 3;
        }

        case OP_CLOSURE: {
            NEED(2);
            uint32_t idx = code[ip + 1];
            if (!checkConstant(v, ip, idx, false)) return -1;
            Value fnVal = chunk->constants.values[idx];
            if (!IS_FUNCTION(fnVal)) {
                fail(v, "OP_CLOSURE constant is not a function", ip);
                return -1;
            }
            int upvalues = AS_FUNCTION(fnVal)->upvalueCount;
            if (upvalues < 0 || upvalues > 255) {
                fail(v, "OP_CLOSURE function has invalid upvalue count", ip);
                return -1;
            }
            NEED(2 + 2 * upvalues);
            v->netDelta[ip] = 1;
            return 2 + 2 * upvalues;
        }
        case OP_CLOSURE_LONG: {
            NEED(4);
            uint32_t idx = (uint32_t)code[ip + 1] | ((uint32_t)code[ip + 2] << 8) |
                           ((uint32_t)code[ip + 3] << 16);
            if (!checkConstant(v, ip, idx, false)) return -1;
            Value fnVal = chunk->constants.values[idx];
            if (!IS_FUNCTION(fnVal)) {
                fail(v, "OP_CLOSURE constant is not a function", ip);
                return -1;
            }
            int upvalues = AS_FUNCTION(fnVal)->upvalueCount;
            if (upvalues < 0 || upvalues > 255) {
                fail(v, "OP_CLOSURE function has invalid upvalue count", ip);
                return -1;
            }
            NEED(4 + 2 * upvalues);
            v->netDelta[ip] = 1;
            return 4 + 2 * upvalues;
        }
        case OP_CLOSE_UPVALUE:
            v->minRequired[ip] = 1;
            v->netDelta[ip] = -1;
            return 1;
        case OP_RETURN:
            v->minRequired[ip] = 1;
            v->terminates[ip] = true;
            return 1;

        case OP_THROW:
            // Pops the thrown value and unwinds to a handler (or
            // aborts the run); execution never falls through.
            v->minRequired[ip] = 1;
            v->terminates[ip] = true;
            return 1;

        case OP_ACTOR_SEND:
        case OP_ACTOR_REQUEST:
            // [receiver, message] -> [result]; the handler runs
            // inline through a pushed call frame, like OP_CALL.
            NEED(2);
            v->netDelta[ip] = -1;
            return 1;

        case OP_CLASS:
            NEED(2);
            if (!CONST_BYTE(1, true)) return -1;
            v->netDelta[ip] = 1;
            return 2;
        case OP_CLASS_LONG: {
            NEED(4);
            uint32_t idx = (uint32_t)code[ip + 1] | ((uint32_t)code[ip + 2] << 8) |
                           ((uint32_t)code[ip + 3] << 16);
            if (!checkConstant(v, ip, idx, true)) return -1;
            v->netDelta[ip] = 1;
            return 4;
        }
        case OP_INHERIT:
            v->minRequired[ip] = 2;
            v->netDelta[ip] = -1;
            return 1;
        case OP_METHOD:
            NEED(2);
            if (!CONST_BYTE(1, true)) return -1;
            v->minRequired[ip] = 2; /* class + closure */
            v->netDelta[ip] = -1;
            return 2;
        case OP_METHOD_LONG: {
            NEED(4);
            uint32_t idx = (uint32_t)code[ip + 1] | ((uint32_t)code[ip + 2] << 8) |
                           ((uint32_t)code[ip + 3] << 16);
            if (!checkConstant(v, ip, idx, true)) return -1;
            v->minRequired[ip] = 2; /* class + closure */
            v->netDelta[ip] = -1;
            return 4;
        }
        case OP_USE:
            NEED(2);
            if (!CONST_BYTE(1, true)) return -1;
            return 2;
        case OP_USE_LONG: {
            NEED(4);
            uint32_t idx = (uint32_t)code[ip + 1] | ((uint32_t)code[ip + 2] << 8) |
                           ((uint32_t)code[ip + 3] << 16);
            if (!checkConstant(v, ip, idx, true)) return -1;
            return 4;
        }

        case OP_TRY:
            /* The VM discards this short offset; the compiler patches it
             * to the handler entry. Validate it like a jump target. */
            NEED(3);
            v->jumpTarget[ip] = ip + 3 + SHORT_JUMP();
            return 3;
        case OP_CATCH:
        case OP_END_TRY:
            return 1;

        case OP_INTERFACE:
        case OP_TRAIT:
            NEED(2);
            if (!CONST_BYTE(1, true)) return -1;
            v->netDelta[ip] = 1;
            return 2;
        case OP_INTERFACE_LONG:
        case OP_TRAIT_LONG: {
            NEED(4);
            uint32_t idx = (uint32_t)code[ip + 1] | ((uint32_t)code[ip + 2] << 8) |
                           ((uint32_t)code[ip + 3] << 16);
            if (!checkConstant(v, ip, idx, true)) return -1;
            v->netDelta[ip] = 1;
            return 4;
        }
        case OP_IMPLEMENT:
            v->minRequired[ip] = 2;
            v->netDelta[ip] = -1;
            return 1;
        case OP_MAKE_FOREIGN:
            v->minRequired[ip] = 2;
            v->netDelta[ip] = -1;
            return 1;

        case OP_MAKE_TENSOR: {
            NEED(6); /* opcode + dimCount + 4-byte element count */
            int dimCount = code[ip + 1];
            uint32_t elementCount = readU32LE(code + ip + 2);
            int total = 1 + 1 + 4 + 4 * dimCount; /* opcode+dimCount+elementCount+dims */
            NEED(total);
            /* Mirror the VM's own sanity limits so a hostile chunk
             * cannot smuggle an allocation bomb past the checks the
             * VM performs at run time. */
            long long totalSize = (dimCount > 0) ? 1 : 0;
            for (int i = 0; i < dimCount; i++) {
                uint32_t d = readU32LE(code + ip + 6 + 4 * i);
                if (d > 1000000u) {
                    fail(v, "tensor dimension exceeds VM limit", ip);
                    return -1;
                }
                totalSize *= (long long)d;
                if (totalSize > 100000000LL) {
                    fail(v, "tensor total size exceeds VM limit", ip);
                    return -1;
                }
            }
            (void)totalSize;
            if (elementCount > (uint32_t)INT_MAX) {
                fail(v, "tensor element count out of range", ip);
                return -1;
            }
            /* Pops elementCount values, pushes the tensor. */
            v->minRequired[ip] = (int)elementCount;
            v->netDelta[ip] = 1 - (int)elementCount;
            return total;
        }
        case OP_UNWRAP:
            v->minRequired[ip] = 1; /* replaces top of stack */
            return 1;

        case OP_CONTEXT:
            NEED(2);
            if (!CONST_BYTE(1, true)) return -1;
            v->netDelta[ip] = 1;
            return 2;
        case OP_CONTEXT_LONG: {
            NEED(4);
            uint32_t idx = (uint32_t)code[ip + 1] | ((uint32_t)code[ip + 2] << 8) |
                           ((uint32_t)code[ip + 3] << 16);
            if (!checkConstant(v, ip, idx, true)) return -1;
            v->netDelta[ip] = 1;
            return 4;
        }
        case OP_LAYER:
            NEED(2);
            if (!CONST_BYTE(1, true)) return -1;
            /* context below the new layer is optional: top-level
               layers have none (bound globally instead) */
            v->netDelta[ip] = 1;
            return 2;
        case OP_LAYER_LONG: {
            NEED(4);
            uint32_t idx = (uint32_t)code[ip + 1] | ((uint32_t)code[ip + 2] << 8) |
                           ((uint32_t)code[ip + 3] << 16);
            if (!checkConstant(v, ip, idx, true)) return -1;
            /* context below the new layer is optional: top-level
               layers have none (bound globally instead) */
            v->netDelta[ip] = 1;
            return 4;
        }
        case OP_ACTIVATE:
            v->minRequired[ip] = 1;
            v->netDelta[ip] = -1;
            return 1;
        case OP_END_ACTIVATE:
            return 1;

        case OP_INTENT: {
            NEED(6);
            if (!CONST_BYTE(1, true)) return -1;
            uint32_t pCount = readU32LE(code + ip + 2);
            if (pCount > (uint32_t)INT_MAX) {
                fail(v, "intent parameter count out of range", ip);
                return -1;
            }
            v->netDelta[ip] = 1;
            return 6;
        }
        case OP_INTENT_LONG: {
            NEED(8);
            uint32_t idx = (uint32_t)code[ip + 1] | ((uint32_t)code[ip + 2] << 8) |
                           ((uint32_t)code[ip + 3] << 16);
            if (!checkConstant(v, ip, idx, true)) return -1;
            uint32_t pCount = readU32LE(code + ip + 4);
            if (pCount > (uint32_t)INT_MAX) {
                fail(v, "intent parameter count out of range", ip);
                return -1;
            }
            v->netDelta[ip] = 1;
            return 8;
        }
        case OP_RESOLVER: {
            NEED(6);
            if (!CONST_BYTE(1, true)) return -1;
            uint32_t target = readU32LE(code + ip + 2);
            if (!checkConstant(v, ip, target, true)) return -1;
            NEED(10);
            uint32_t patCount = readU32LE(code + ip + 6);
            if (patCount > (uint32_t)INT_MAX / 4) {
                fail(v, "resolver pattern count out of range", ip);
                return -1;
            }
            NEED(10 + (int)patCount * 4);
            for (uint32_t pi = 0; pi < patCount; pi++) {
                uint32_t enc = readU32LE(code + ip + 10 + (int)pi * 4);
                if (enc != 0 && !checkConstant(v, ip, enc - 1, false)) return -1;
            }
            v->minRequired[ip] = 1; /* handler closure */
            return 10 + (int)patCount * 4; /* pops handler, pushes resolver */
        }
        case OP_RESOLVER_LONG: {
            NEED(8);
            uint32_t nameIdx = (uint32_t)code[ip + 1] | ((uint32_t)code[ip + 2] << 8) |
                               ((uint32_t)code[ip + 3] << 16);
            if (!checkConstant(v, ip, nameIdx, true)) return -1;
            uint32_t target = readU32LE(code + ip + 4);
            if (!checkConstant(v, ip, target, true)) return -1;
            NEED(12);
            uint32_t patCount = readU32LE(code + ip + 8);
            if (patCount > (uint32_t)INT_MAX / 4) {
                fail(v, "resolver pattern count out of range", ip);
                return -1;
            }
            NEED(12 + (int)patCount * 4);
            for (uint32_t pi = 0; pi < patCount; pi++) {
                uint32_t enc = readU32LE(code + ip + 12 + (int)pi * 4);
                if (enc != 0 && !checkConstant(v, ip, enc - 1, false)) return -1;
            }
            v->minRequired[ip] = 1; /* handler closure */
            return 12 + (int)patCount * 4; /* pops handler, pushes resolver */
        }

        case OP_HALT:
            v->terminates[ip] = true;
            return 1;

        default:
            fail(v, "unknown opcode", ip);
            return -1;
    }
#undef NEED
#undef CONST_BYTE
#undef SHORT_JUMP
}

/* ------------------------------------------------------------------ */
/* Dataflow pass                                                       */
/* ------------------------------------------------------------------ */

static bool propagate(Verifier* v, int target, int depth, int* worklist,
                      int* worklistCount) {
    if (depth < 0 || depth > STACK_MAX) {
        return fail(v, "operand stack depth out of range", target);
    }
    if (!v->depthKnown[target]) {
        v->depthKnown[target] = 1;
        v->depth[target] = depth;
        worklist[(*worklistCount)++] = target;
        return true;
    }
    if (v->depth[target] != depth) {
        return fail(v, "inconsistent operand stack depth at merge point", target);
    }
    return true;
}

static bool runDataflow(Verifier* v) {
    Chunk* chunk = v->chunk;
    const int count = chunk->count;

    int* worklist = (int*)malloc(sizeof(int) * (size_t)count);
    if (!worklist) return fail(v, "out of memory during verification", 0);
    int worklistCount = 0;

    bool ok = propagate(v, 0, 0, worklist, &worklistCount);

    while (ok && worklistCount > 0) {
        int ip = worklist[--worklistCount];
        int depthHere = v->depth[ip];
        int len = v->instrLen[ip];
        if (len <= 0) { /* cannot happen after a clean decode pass */
            ok = fail(v, "internal decode error during dataflow", ip);
            break;
        }

        if (depthHere < v->minRequired[ip]) {
            ok = fail(v, "operand stack underflow", ip);
            break;
        }
        int out = depthHere + v->netDelta[ip];

        /* Exception-handler entry edge: when execution is inside the
         * protected range, a runtime error unwinds to handler_ip with
         * the stack reset to frame->slots + stack_depth and the error
         * message pushed. frame-relative depth there equals the depth
         * at the range start plus one (the message). */
        for (int h = 0; h < chunk->exceptionHandlers.count && ok; h++) {
            ExceptionHandler* handler = &chunk->exceptionHandlers.handlers[h];
            if ((int)handler->start_ip == ip) {
                ok = propagate(v, (int)handler->handler_ip, depthHere + 1,
                               worklist, &worklistCount);
            }
        }
        if (!ok) break;

        int target = v->jumpTarget[ip];
        if (target >= 0 && chunk->code[ip] != OP_TRY) {
            /* OP_TRY's short operand is informational (the VM ignores
             * it and handlers live in the exception table), so it is
             * boundary-checked in the decode pass but is not a
             * control-flow edge. */
            if (!propagate(v, target, out, worklist, &worklistCount)) {
                ok = false;
                break;
            }
        }

        if (!v->terminates[ip]) {
            int next = ip + len;
            if (next >= count) {
                ok = fail(v, "execution falls off the end of the chunk", ip);
                break;
            }
            if (!propagate(v, next, out, worklist, &worklistCount)) {
                ok = false;
                break;
            }
        }
    }

    free(worklist);
    return ok;
}

/* ------------------------------------------------------------------ */
/* Whole-chunk verification                                            */
/* ------------------------------------------------------------------ */

static bool verifyChunkInternal(Verifier* v, FunctionSet* seen, int nesting) {
    Chunk* chunk = v->chunk;

    if (!chunk || !chunk->code || chunk->count <= 0) {
        return fail(v, "chunk has no code", 0);
    }
    if (chunk->constants.count < 0 ||
        (chunk->constants.count > 0 && chunk->constants.values == NULL)) {
        return fail(v, "chunk constant pool is malformed", 0);
    }
    const int count = chunk->count;

    v->isBoundary = (uint8_t*)calloc((size_t)count, 1);
    v->instrLen = (int*)calloc((size_t)count, sizeof(int));
    v->minRequired = (int*)calloc((size_t)count, sizeof(int));
    v->netDelta = (int*)calloc((size_t)count, sizeof(int));
    v->jumpTarget = (int*)malloc(sizeof(int) * (size_t)count);
    v->terminates = (bool*)calloc((size_t)count, sizeof(bool));
    v->depth = (int*)calloc((size_t)count, sizeof(int));
    v->depthKnown = (uint8_t*)calloc((size_t)count, 1);
    bool allocated = v->isBoundary && v->instrLen && v->minRequired && v->netDelta &&
                     v->jumpTarget && v->terminates && v->depth && v->depthKnown;
    if (!allocated) {
        fail(v, "out of memory during verification", 0);
        goto cleanup;
    }
    for (int i = 0; i < count; i++) v->jumpTarget[i] = -1;

    /* Decode pass: every byte must belong to a well-formed instruction. */
    for (int ip = 0; ip < count;) {
        v->isBoundary[ip] = 1;
        int len = decodeInstruction(v, ip);
        if (len < 0) goto cleanup;
        v->instrLen[ip] = len;
        ip += len;
    }

    /* Jump targets must land on instruction boundaries. */
    for (int ip = 0; ip < count; ip++) {
        if (!v->isBoundary[ip]) continue;
        int target = v->jumpTarget[ip];
        if (target >= 0) {
            if (target >= count || !v->isBoundary[target]) {
                fail(v, "jump target is not an instruction boundary", ip);
                goto cleanup;
            }
        }
    }

    /* Exception handler ranges. */
    for (int h = 0; h < chunk->exceptionHandlers.count; h++) {
        ExceptionHandler* handler = &chunk->exceptionHandlers.handlers[h];
        if (handler->start_ip > handler->end_ip ||
            handler->end_ip > (size_t)count ||
            handler->handler_ip >= (size_t)count) {
            fail(v, "exception handler range out of bounds", (int)handler->handler_ip);
            goto cleanup;
        }
        if (handler->start_ip < (size_t)count &&
            !v->isBoundary[handler->start_ip]) {
            fail(v, "exception handler start is not an instruction boundary",
                 (int)handler->start_ip);
            goto cleanup;
        }
        if (!v->isBoundary[handler->handler_ip]) {
            fail(v, "exception handler entry is not an instruction boundary",
                 (int)handler->handler_ip);
            goto cleanup;
        }
        if (handler->stack_depth < -1 || handler->stack_depth > STACK_MAX) {
            fail(v, "exception handler stack depth out of range",
                 (int)handler->handler_ip);
            goto cleanup;
        }
    }

    if (!runDataflow(v)) goto cleanup;

    /* Recurse into nested function constants. */
    if (nesting < VERIFY_MAX_NESTING) {
        for (int i = 0; i < chunk->constants.count; i++) {
            Value constant = chunk->constants.values[i];
            if (!IS_FUNCTION(constant)) continue;
            ObjFunction* fn = AS_FUNCTION(constant);
            if (functionSetContains(seen, fn)) continue;
            if (!functionSetAdd(seen, fn)) {
                fail(v, "out of memory during verification", i);
                goto cleanup;
            }
            Verifier nested;
            memset(&nested, 0, sizeof(nested));
            nested.chunk = &fn->chunk;
            nested.sourceName = v->sourceName;
            if (!verifyChunkInternal(&nested, seen, nesting + 1)) {
                /* Preserve the innermost error (already recorded in the
                 * nested verifier); chain our failure through it. */
                v->errorMessage = nested.errorMessage;
                v->errorOffset = nested.errorOffset;
                /* nested arrays were freed by its own cleanup */
                goto cleanup;
            }
        }
    } else {
        /* Extremely deep nesting: still refuse to verify deeper rather
         * than risk unbounded recursion on a hostile chunk graph. */
        fail(v, "function nesting exceeds verification limit", 0);
        goto cleanup;
    }

cleanup:
    free(v->isBoundary);
    free(v->instrLen);
    free(v->minRequired);
    free(v->netDelta);
    free(v->jumpTarget);
    free(v->terminates);
    free(v->depth);
    free(v->depthKnown);
    v->isBoundary = NULL;
    v->instrLen = NULL;
    return v->errorMessage == NULL && allocated;
}

static bool verificationDisabled(void) {
    const char* env = getenv("PROXPL_NO_VERIFY");
    return env != NULL && env[0] != '\0' && strcmp(env, "0") != 0;
}

static bool verifyTopLevel(Chunk* chunk, const char* sourceName) {
    if (verificationDisabled()) return true;

    Verifier v;
    memset(&v, 0, sizeof(v));
    v.chunk = chunk;
    v.sourceName = sourceName != NULL ? sourceName : "<bytecode>";
    v.errorOffset = -1;

    FunctionSet seen;
    memset(&seen, 0, sizeof(seen));

    bool ok = verifyChunkInternal(&v, &seen, 0);
    free(seen.items);

    if (!ok) {
        fprintf(stderr, "Bytecode verification failed (%s): %s",
                v.sourceName, v.errorMessage ? v.errorMessage : "unknown error");
        if (v.errorOffset >= 0) fprintf(stderr, " at offset %d", v.errorOffset);
        fprintf(stderr, "\n");
    }
    return ok;
}

bool verifyChunk(Chunk* chunk, const char* sourceName) {
    return verifyTopLevel(chunk, sourceName);
}

bool verifyFunction(ObjFunction* function, const char* sourceName) {
    if (!function) return false;
    return verifyTopLevel(&function->chunk, sourceName);
}
