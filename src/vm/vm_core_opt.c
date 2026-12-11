// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.
//

/*
 * vm_core_opt.c
 *
 * Optimized VM core loop prototype for ProXPL.
 * - computed-goto dispatch (gcc/clang)
 * - inline caching skeleton for call targets/property lookup
 * - fast numeric path for binary arithmetic (type-specialized)
 *
 * This file is a drop-in experimental core; it is intentionally self-contained
 * and documents the optimizations to be integrated into the main VM.
 */

#include "../../include/bytecode.h"
#include "../../include/value.h"
#include "../../include/object.h"
#include <stdio.h>
#include <string.h>

/* Inline cache entry for call targets / property access */
typedef struct {
    uint32_t site_pc; /* bytecode pc of the call/property */
    const char *target_name; /* cached name (for simple engines) */
    void *native_ptr; /* direct native function pointer if resolved */
    uint32_t hit_count;
} ICEntry;

/* Micro-optimization: expect/likely macros for branch prediction */
#if defined(__GNUC__)
#define likely(x)   __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#else
#define likely(x)   (x)
#define unlikely(x) (x)
#endif

#define VM_OPT_STACK_SIZE 2048

/* Optimized dispatch; similar to vm_dispatch but with fast-paths and IC hooks */
int vm_execute_optimized(const Chunk *chunk) {
    if (!chunk || !chunk->code || chunk->count < 0) return -1;
    size_t ip = 0;
    Value stack[VM_OPT_STACK_SIZE];
    int sp = 0;

    /* small polymorphic inline cache for demonstration */
    ICEntry icache[64];
    memset(icache, 0, sizeof(icache));

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"
    static void * const dispatch_table[256] = {
        [0 ... 255]    = &&do_INVALID,
        [OP_NOP]       = &&do_NOP,
        [OP_CONSTANT]  = &&do_CONSTANT,
        [OP_CALL]      = &&do_CALL,
        [OP_ADD]       = &&do_ADD_FAST,
        [OP_HALT]      = &&do_HALT,
        [OP_SUBTRACT]  = &&do_SUB_FAST,
        [OP_MULTIPLY]  = &&do_MUL_FAST,
        [OP_DIVIDE]    = &&do_DIV_FAST,
        [OP_RETURN]    = &&do_HALT,
        [OP_POP]       = &&do_POP
    };
#pragma GCC diagnostic pop
#define DISPATCH() goto *dispatch_table[op]
#else
#define DISPATCH() goto dispatch_switch
#endif

    for (;;) {
        if (ip >= (size_t)chunk->count) return 0;
        uint8_t op = chunk->code[ip++];

#if defined(__GNUC__) || defined(__clang__)
        /* Fix 2: all unregistered slots land at do_INVALID safely */
        DISPATCH();

        do_NOP: { continue; }

        do_CONSTANT: {
            if (unlikely(ip >= (size_t)chunk->count || sp >= VM_OPT_STACK_SIZE)) return -1;
            uint8_t idx = chunk->code[ip++];
            stack[sp++] = consttable_get(chunk, (size_t)idx);
            continue;
        }

        /* Fast numeric add - type-specialized path */
        do_ADD_FAST: {
            if (unlikely(sp < 2)) return -1;
            Value b = stack[--sp];
            Value a = stack[--sp];
            if (likely(IS_NUMBER(a) && IS_NUMBER(b))) {
                Value r = NUMBER_VAL(AS_NUMBER(a) + AS_NUMBER(b));
                stack[sp++] = r; continue;
            }
            /* fallback to generic add handler - simple example */
            fprintf(stderr, "slow path: non-number add\n");
            return -1;
        }

        do_CALL: {
            /* inline cache lookup (very simple) */
            size_t saved_ip = ip;
            
            // Assume OP_CALL format: [OP_CALL] [ArgCount] (1 byte)
            // Note: This logic must match the compiler's emission for OP_CALL.
            // Earlier files hinted at variable length, but simple compiler usually emits [OP] [Byte].
            // If invalid, we return error.
            if (ip >= (size_t)chunk->count) return -1;
            uint8_t argc = chunk->code[ip++];
            
            // For this optimized core, we assume the callee is on the stack *before* args? 
            // Or is it a constant call? The 'vm_execute_simple' used const index.
            // Standard ProXPL usually pushes callee then args.
            // Let's assume standard stack: [Callee] [Arg1] ... [ArgN]
            // We peak at stack[sp - 1 - argc] to find callee.
            
            if (sp < argc + 1) return -1;
            Value callee = stack[sp - 1 - argc];

            /* probe icache for site */
            uint32_t site = (uint32_t)(saved_ip & 63);
            ICEntry *ent = &icache[site];
            if (ent->site_pc == (uint32_t)saved_ip && ent->native_ptr) {
                ent->hit_count++;
                /* call native_ptr directly (demo only) */
                typedef Value (*native_fn)(int, Value*);
                native_fn fn = (native_fn)ent->native_ptr;
                Value ret = fn((int)argc, &stack[sp - argc]);
                sp -= (argc + 1); // Pop callee too
                if (unlikely(sp >= VM_OPT_STACK_SIZE)) return -1;
                stack[sp++] = ret; continue;
            }

            /* resolve and fill cache (demo: only 'print') */
            if (IS_STRING(callee) && strcmp(AS_CSTRING(callee), "print") == 0) {
                /* cache a sentinel to native print handler */
                ent->site_pc = (uint32_t)saved_ip;
                ent->target_name = AS_CSTRING(callee);
                ent->native_ptr = NULL; /* optionally assign a function pointer */
                /* fallback: implement print directly */
                for (int i = (int)argc - 1; i >= 0; --i) {
                    Value arg = stack[--sp];
                    if (IS_STRING(arg)) fputs(AS_CSTRING(arg), stdout);
                    else if (IS_NUMBER(arg)) printf("%g", AS_NUMBER(arg));
                    else if (IS_BOOL(arg)) fputs(AS_BOOL(arg)?"true":"false", stdout);
                    else fputs("<obj>", stdout);
                    if (i) putchar(' ');
                }
                putchar('\n');
                sp--; // Pop callee
                stack[sp++] = NIL_VAL; continue;
            }

            fprintf(stderr, "unsupported call target\n"); return -1;
        }

        do_HALT: { return 0; }

        /* Fast paths for remaining arithmetic ops */
        do_SUB_FAST: {
            if (unlikely(sp < 2)) return -1;
            Value b = stack[--sp], a = stack[--sp];
            if (likely(IS_NUMBER(a) && IS_NUMBER(b))) {
                stack[sp++] = NUMBER_VAL(AS_NUMBER(a) - AS_NUMBER(b)); continue;
            }
            fprintf(stderr, "[vm_core_opt] slow path: non-number subtract\n"); return -1;
        }
        do_MUL_FAST: {
            if (unlikely(sp < 2)) return -1;
            Value b = stack[--sp], a = stack[--sp];
            if (likely(IS_NUMBER(a) && IS_NUMBER(b))) {
                stack[sp++] = NUMBER_VAL(AS_NUMBER(a) * AS_NUMBER(b)); continue;
            }
            fprintf(stderr, "[vm_core_opt] slow path: non-number multiply\n"); return -1;
        }
        do_DIV_FAST: {
            if (unlikely(sp < 2)) return -1;
            Value b = stack[--sp], a = stack[--sp];
            if (likely(IS_NUMBER(a) && IS_NUMBER(b))) {
                if (unlikely(AS_NUMBER(b) == 0.0)) {
                    fprintf(stderr, "[vm_core_opt] runtime error: division by zero\n"); return -1;
                }
                stack[sp++] = NUMBER_VAL(AS_NUMBER(a) / AS_NUMBER(b)); continue;
            }
            fprintf(stderr, "[vm_core_opt] slow path: non-number divide\n"); return -1;
        }
        do_POP: {
            if (sp > 0) sp--;
            continue;
        }
        do_INVALID: {
            /* Fix 2: safe catch-all — no NULL jump, no UB */
            fprintf(stderr, "[vm_core_opt] unrecognized opcode 0x%02X at ip=%zu\n",
                    chunk->code[ip - 1], ip - 1);
            return -1;
        }

#else
        switch (op) {
            case OP_NOP: break;
            case OP_POP: if (sp > 0) sp--; break;
            case OP_CONSTANT: {
                if (ip >= (size_t)chunk->count || sp >= VM_OPT_STACK_SIZE) return -1;
                uint8_t idx = chunk->code[ip++];
                stack[sp++] = consttable_get(chunk, (size_t)idx);
            } break;
            case OP_ADD: {
                if (sp < 2) return -1; Value b = stack[--sp]; Value a = stack[--sp];
                if (IS_NUMBER(a) && IS_NUMBER(b)) { 
                    stack[sp++] = NUMBER_VAL(AS_NUMBER(a) + AS_NUMBER(b)); 
                } else { fprintf(stderr, "slow path: non-number add\n"); return -1; }
            } break;
            case OP_SUBTRACT: {
                if (sp < 2) return -1; Value b = stack[--sp]; Value a = stack[--sp];
                if (IS_NUMBER(a) && IS_NUMBER(b)) {
                    stack[sp++] = NUMBER_VAL(AS_NUMBER(a) - AS_NUMBER(b));
                } else { fprintf(stderr, "slow path: non-number subtract\n"); return -1; }
            } break;
            case OP_MULTIPLY: {
                if (sp < 2) return -1; Value b = stack[--sp]; Value a = stack[--sp];
                if (IS_NUMBER(a) && IS_NUMBER(b)) {
                    stack[sp++] = NUMBER_VAL(AS_NUMBER(a) * AS_NUMBER(b));
                } else { fprintf(stderr, "slow path: non-number multiply\n"); return -1; }
            } break;
            case OP_DIVIDE: {
                if (sp < 2) return -1; Value b = stack[--sp]; Value a = stack[--sp];
                if (IS_NUMBER(a) && IS_NUMBER(b)) {
                    if (AS_NUMBER(b) == 0.0) { fprintf(stderr, "runtime error: division by zero\n"); return -1; }
                    stack[sp++] = NUMBER_VAL(AS_NUMBER(a) / AS_NUMBER(b));
                } else { fprintf(stderr, "slow path: non-number divide\n"); return -1; }
            } break;
            case OP_CALL: {
                if (ip >= (size_t)chunk->count) return -1; 
                uint8_t argc = chunk->code[ip++];
                if (sp < argc + 1) return -1;
                Value callee = stack[sp - 1 - argc];
                
                if (IS_STRING(callee) && strcmp(AS_CSTRING(callee), "print") == 0) {
                    for (int i = (int)argc - 1; i >= 0; --i) { 
                        Value arg = stack[--sp]; 
                        if (IS_STRING(arg)) fputs(AS_CSTRING(arg), stdout); 
                        else if (IS_NUMBER(arg)) printf("%g", AS_NUMBER(arg)); 
                        else fputs("<obj>", stdout); 
                        if (i) putchar(' ');
                    } 
                    putchar('\n'); 
                    sp--; // Pop callee
                    if (sp >= VM_OPT_STACK_SIZE) return -1;
                    stack[sp++] = NIL_VAL; 
                    break;
                }
                fprintf(stderr, "unsupported call target\n"); return -1;
            }
            case OP_RETURN:
            case OP_HALT:
                return 0;
            default:
                fprintf(stderr, "[vm_core_opt] unrecognized opcode 0x%02X at ip=%zu\n",
                        op, ip - 1);
                return -1;
        }
#endif
    }

    return 0;
}
