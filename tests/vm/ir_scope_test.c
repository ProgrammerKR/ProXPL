// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-22
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.
// --------------------------------------------------

/* ir_scope_test.c
 * Scope-management tests for the SSA IR generator (upstream issue #41).
 *
 * The IR symbol table is a scope stack: declarations are pushed and
 * popped on scope exit, lookup finds the nearest enclosing binding,
 * and same-named variables in sibling scopes or different functions
 * must not interfere. Out-of-scope references must fail resolution
 * ("Undefined IR variable"), which this test observes on stderr
 * while also walking the generated IR to count allocas/blocks.
 *
 * Covered regressions (previously broken):
 *   - variables declared in if/else branches leaked into the merge
 *     block and into the sibling branch;
 *   - variables declared in a while body leaked past the loop;
 *   - for loops were not lowered at all (silently dropped).
 *
 * Build (from repo root, after `make`):
 *   gcc -Iinclude -Isrc -Isrc/pxcf/include -Isrc/pxcf/src \
 *       -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE \
 *       tests/vm/ir_scope_test.c \
 *       $(find build/obj -name '*.o' ! -name 'main.o') -lm -o /tmp/ir_scope_test
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "common.h"
#include "ir.h"
#include "parser.h"
#include "scanner.h"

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

/* Parse + generate IR while capturing stderr into a malloc'd buffer. */
static IRModule* generateCapturing(const char* source, char** capturedStderr) {
    *capturedStderr = NULL;

    Scanner scanner;
    initScanner(&scanner, source);
    const int tokenCap = 8192;
    Token* tokens = (Token*)malloc(sizeof(Token) * (size_t)tokenCap);
    if (!tokens) return NULL;
    int tokenCount = 0;
    for (;;) {
        if (tokenCount >= tokenCap) { free(tokens); return NULL; }
        Token token = scanToken(&scanner);
        tokens[tokenCount++] = token;
        if (token.type == TOKEN_ERROR) { free(tokens); return NULL; }
        if (token.type == TOKEN_EOF) break;
    }

    Parser parser;
    initParser(&parser, tokens, tokenCount, source);
    StmtList* statements = parse(&parser);
    free(tokens);
    if (!statements || parser.hadError) {
        if (statements) freeStmtList(statements);
        return NULL;
    }

    fflush(stderr);
    int savedStderr = dup(fileno(stderr));
    FILE* captureFile = tmpfile();
    if (captureFile) dup2(fileno(captureFile), fileno(stderr));

    IRModule* module = generateSSA_IR(statements);

    fflush(stderr);
    if (captureFile) {
        dup2(savedStderr, fileno(stderr));
        long size = ftell(captureFile);
        rewind(captureFile);
        char* buf = (char*)malloc((size_t)size + 1);
        if (buf) {
            size_t read = fread(buf, 1, (size_t)size, captureFile);
            buf[read] = '\0';
            *capturedStderr = buf;
        }
        fclose(captureFile);
    }
    if (savedStderr >= 0) close(savedStderr);

    freeStmtList(statements);
    (void)module;
    return module;
}

static IRFunction* findFunction(IRModule* module, const char* name) {
    if (!module) return NULL;
    for (int i = 0; i < module->funcCount; i++) {
        if (module->functions[i] && module->functions[i]->name &&
            strcmp(module->functions[i]->name, name) == 0) {
            return module->functions[i];
        }
    }
    return NULL;
}

static int countOpcodesInFunction(IRFunction* func, IROpcode opcode) {
    int total = 0;
    if (!func) return 0;
    for (int b = 0; b < func->blockCount; b++) {
        for (IRInstruction* instr = func->blocks[b]->first; instr; instr = instr->next) {
            if (instr->opcode == opcode) total++;
        }
    }
    return total;
}

static bool mentionsUndefined(const char* captured, const char* varName) {
    if (!captured) return false;
    char needle[128];
    snprintf(needle, sizeof(needle), "Undefined IR variable: %s", varName);
    return strstr(captured, needle) != NULL;
}

static void runCase(const char* name, const char* source,
                    const char* undefinedVar /* NULL = expect clean */) {
    char* captured = NULL;
    IRModule* module = generateCapturing(source, &captured);
    bool ok = module != NULL;
    if (undefinedVar) {
        ok = ok && mentionsUndefined(captured, undefinedVar);
    } else {
        ok = ok && !mentionsUndefined(captured, "");
        /* Any "Undefined IR variable" at all is a failure here; the
         * empty-needle check above only matches the prefix, so also
         * scan for the marker directly. */
        ok = ok && !(captured && strstr(captured, "Undefined IR variable") != NULL);
    }
    if (!ok && captured) {
        printf("     (captured stderr: %s)\n", captured);
    }
    expect(name, ok);
    if (module) freeIRModule(module);
    free(captured);
}

int main(void) {
    setbuf(stdout, NULL);
    printf("ir_scope_test: IR generator scope tests (issue #41)\n");

    /* Same local name in two functions: isolated allocas, no errors. */
    {
        char* captured = NULL;
        IRModule* module = generateCapturing(
            "func f() { let x = 1; return x; } "
            "func g() { let x = 2; return x; }",
            &captured);
        bool ok = module != NULL &&
                  findFunction(module, "f") != NULL &&
                  findFunction(module, "g") != NULL &&
                  countOpcodesInFunction(findFunction(module, "f"), IR_OP_ALLOCA) == 1 &&
                  countOpcodesInFunction(findFunction(module, "g"), IR_OP_ALLOCA) == 1 &&
                  !(captured && strstr(captured, "Undefined IR variable") != NULL);
        expect("same name in separate functions stays isolated", ok);
        if (module) freeIRModule(module);
        free(captured);
    }

    /* Shadowing in a nested block: both bindings allocate, outer
     * remains visible after the block. */
    {
        char* captured = NULL;
        IRModule* module = generateCapturing(
            "func f() { let x = 1; { let x = 2; } return x; }",
            &captured);
        bool ok = module != NULL &&
                  countOpcodesInFunction(findFunction(module, "f"), IR_OP_ALLOCA) == 2 &&
                  !(captured && strstr(captured, "Undefined IR variable") != NULL);
        expect("nested block shadowing keeps both bindings scoped", ok);
        if (module) freeIRModule(module);
        free(captured);
    }

    /* Parameter shadowed by a block local, param visible afterwards. */
    runCase("block local can shadow a parameter",
            "func f(x) { { let x = 2; } return x; }", NULL);

    /* if-branch declarations do not leak into the merge block. */
    runCase("if-branch variable does not leak past the branch",
            "func f(c) { if (c) { let y = 1; } return y; }", "y");

    /* The else branch cannot see the then branch's variables. */
    runCase("else branch cannot see then-branch variables",
            "func f(c) { if (c) { let y = 1; } else { return y; } }", "y");

    /* while-body declarations do not leak past the loop. */
    runCase("while-body variable does not leak past the loop",
            "func f(c) { while (c) { let z = 1; } return z; }", "z");

    /* for loops lower to IR and their init variable is loop-scoped. */
    {
        char* captured = NULL;
        IRModule* module = generateCapturing(
            "func f() { let s = 0; for (let i = 0; i < 3; i = i + 1) { s = s + i; } return s; }",
            &captured);
        IRFunction* f = findFunction(module, "f");
        bool ok = module != NULL && f != NULL && f->blockCount >= 3 &&
                  countOpcodesInFunction(f, IR_OP_ALLOCA) >= 2 &&
                  !(captured && strstr(captured, "Undefined IR variable") != NULL);
        expect("for loop lowers with loop-scoped init variable", ok);
        if (module) freeIRModule(module);
        free(captured);
    }

    runCase("for init variable does not leak past the loop",
            "func f() { for (let i = 0; i < 3; i = i + 1) { } return i; }", "i");

    printf("ir_scope_test: %d run, %d failed\n", testsRun, testsFailed);
    return testsFailed == 0 ? 0 : 1;
}
