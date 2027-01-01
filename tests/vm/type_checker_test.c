// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.
// --------------------------------------------------

/* type_checker_test.c
 * Unit tests for structural type equality and call checking in
 * src/compiler/type_checker.c (upstream issue #40).
 *
 * Each case feeds a source snippet through scanner + parser +
 * checkTypes and asserts on the checker error count:
 *   - incompatible declared function signatures must be rejected
 *     when assigned (return-type and arity structural mismatches);
 *   - identical signatures must be accepted;
 *   - wrong-arity calls to declared functions must be rejected;
 *   - dynamic/unknown-typed code (lambdas without recorded
 *     signatures, unannotated values) must remain permissive.
 *
 * Build (from repo root, after `make`):
 *   gcc -Iinclude -Isrc -Isrc/pxcf/include -Isrc/pxcf/src \
 *       -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE \
 *       tests/vm/type_checker_test.c \
 *       $(find build/obj -name '*.o' ! -name 'main.o') -lm -o /tmp/type_checker_test
 */

#include <stdio.h>
#include <stdlib.h>

#include "common.h"
#include "parser.h"
#include "scanner.h"
#include "type_checker.h"
#include "vm.h"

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

/* Returns the type-checker error count, or -1 on scan/parse failure. */
static int typeErrorCount(const char* source) {
    Scanner scanner;
    initScanner(&scanner, source);

    const int tokenCap = 8192;
    Token* tokens = (Token*)malloc(sizeof(Token) * (size_t)tokenCap);
    if (!tokens) return -1;
    int tokenCount = 0;
    for (;;) {
        if (tokenCount >= tokenCap) { free(tokens); return -1; }
        Token token = scanToken(&scanner);
        tokens[tokenCount++] = token;
        if (token.type == TOKEN_ERROR) { free(tokens); return -1; }
        if (token.type == TOKEN_EOF) break;
    }

    Parser parser;
    initParser(&parser, tokens, tokenCount, source);
    StmtList* statements = parse(&parser);
    int errors = -1;
    if (statements && !parser.hadError) {
        TypeChecker checker;
        initTypeChecker(&checker);
        checkTypes(&checker, statements);
        errors = checker.errorCount;
        freeTypeChecker(&checker);
    }
    if (statements) freeStmtList(statements);
    free(tokens);
    return errors;
}

static void expectErrors(const char* name, const char* source, bool shouldError) {
    int errors = typeErrorCount(source);
    bool ok = shouldError ? (errors > 0) : (errors == 0);
    if (!ok) {
        printf("     (error count was %d for source: %s)\n", errors, source);
    }
    expect(name, ok);
}

/* Parses source and runs it through interpretAST (the embedder entry
 * point), returning its InterpretResult, or -1 on scan/parse failure.
 * Verifies type checking is wired into interpretAST: ill-typed
 * programs must be refused with INTERPRET_COMPILE_ERROR. */
static int interpretAstResult(const char* source) {
    Scanner scanner;
    initScanner(&scanner, source);

    const int tokenCap = 8192;
    Token* tokens = (Token*)malloc(sizeof(Token) * (size_t)tokenCap);
    if (!tokens) return -1;
    int tokenCount = 0;
    for (;;) {
        if (tokenCount >= tokenCap) { free(tokens); return -1; }
        Token token = scanToken(&scanner);
        tokens[tokenCount++] = token;
        if (token.type == TOKEN_ERROR) { free(tokens); return -1; }
        if (token.type == TOKEN_EOF) break;
    }

    Parser parser;
    initParser(&parser, tokens, tokenCount, source);
    StmtList* statements = parse(&parser);
    int result = -1;
    if (statements && !parser.hadError) {
        result = (int)interpretAST(&vm, statements);
    }
    if (statements) freeStmtList(statements);
    free(tokens);
    return result;
}

int main(void) {
    setbuf(stdout, NULL);
    printf("type_checker_test: structural type equality tests (issue #40)\n");

    // The parser allocates string constants through the global VM
    // (the same global-state coupling as upstream issue #39), so the
    // test must initialize it, exactly as src/main.c does.
    initVM(&vm);

    /* --- Accepted programs --- */
    expectErrors("correct-arity call accepted",
                 "func add(a, b) { return a + b; } let x = add(1, 2);",
                 false);
    expectErrors("identical annotated signatures assignable",
                 "func fi() : int { return 1; } "
                 "func gi() : int { return 2; } "
                 "let h = fi; h = gi;",
                 false);
    expectErrors("same unannotated arity assignable",
                 "func f1(a) { return a; } func f2(b) { return b; } "
                 "let h = f1; h = f2;",
                 false);
    expectErrors("lambda (unrecorded signature) assignable to function var",
                 "func f(a) { return a; } let h = f; h = func(x) { return x; };",
                 false);
    expectErrors("recursive call with correct arity accepted",
                 "func fact(n) { if (n <= 1) { return 1; } return n * fact(n - 1); } "
                 "let r = fact(5);",
                 false);
    expectErrors("unknown-typed parameters stay permissive on reassignment",
                 "func f(a) { a = \"now a string\"; a = 1; return a; } let r = f(1);",
                 false);

    /* Method-name scoping: at runtime a bare name inside a method
     * resolves to a local/global, never to a method (methods are
     * reached via this./obj.). The checker used to register method
     * names as bare symbols in the enclosing scope, producing
     * false arity errors on real code (std/lib/regex.prox calls the
     * global split/replace from inside same-named methods) and
     * leaking method names past the class declaration. */
    expectErrors("bare global call inside method not shadowed by method name",
                 "class R { func split(s) { return split(s, \",\"); } } "
                 "func split(a, b) { return a; }",
                 false);
    expectErrors("bare calls inside methods without globals stay permissive",
                 "class R { func split(s) { return split(s, \",\"); } "
                 "func replace(a, b) { return replace(a, \"X\", b); } }",
                 false);
    expectErrors("method name does not leak into enclosing scope",
                 "class R { func g(a) { return a; } } let x = g(1, 2);",
                 false);

    /* Return-statement checking against declared return types. */
    expectErrors("correct declared int return accepted",
                 "func f() : int { return 1; } let x = f();",
                 false);
    expectErrors("int return widens to declared float",
                 "func f() : float { return 1; } let x = f();",
                 false);
    expectErrors("bare return accepted for declared void",
                 "func f() : void { return; } f();",
                 false);
    expectErrors("numeric kinds interchangeable for returns (single runtime number type)",
                 "func f() : int { return 1.5; } let x = f();",
                 false);
    expectErrors("unannotated function return stays permissive",
                 "func f() { return \"s\"; } let x = f();",
                 false);

    /* --- Rejected programs --- */
    expectErrors("return-type structural mismatch rejected on assignment",
                 "func fi() : int { return 1; } "
                 "func fs() : string { return \"s\"; } "
                 "let h = fi; h = fs;",
                 true);
    expectErrors("parameter-count structural mismatch rejected on assignment",
                 "func f1(a) : int { return 1; } "
                 "func f2(a, b) : int { return 2; } "
                 "let h = f1; h = f2;",
                 true);
    expectErrors("too few arguments rejected",
                 "func add(a, b) { return a + b; } let x = add(1);",
                 true);
    expectErrors("too many arguments rejected",
                 "func add(a, b) { return a + b; } let x = add(1, 2, 3);",
                 true);
    expectErrors("return type mismatch rejected",
                 "func f() : int { return \"s\"; } let x = f();",
                 true);
    expectErrors("value return rejected for declared void",
                 "func f() : void { return 1; } f();",
                 true);
    expectErrors("bare return rejected for declared int",
                 "func f() : int { return; } let x = f();",
                 true);
    expectErrors("wrong-arity recursive call rejected",
                 "func f(n) { return f(); } let x = f(1);",
                 true);

    /* Parameter annotations are recorded and enforced (issue #40
     * follow-up): wrong argument kinds are rejected, int widens to
     * float parameters, `any` stays permissive, and annotated
     * parameters carry their type into the body. Builtin arity is
     * enforced too. */
    expectErrors("annotated string param rejects int argument",
                 "func greet(name: string) { return name; } let x = greet(42);",
                 true);
    expectErrors("annotated float param accepts int argument (widening)",
                 "func f(x: float) { return x; } let y = f(3);",
                 false);
    expectErrors("any param accepts any argument",
                 "func f(x: any) { return 1; } let y = f(\"s\");",
                 false);
    expectErrors("annotated param type applies in body (assignment)",
                 "func f(x: int) { x = \"s\"; return x; } let y = f(1);",
                 true);
    expectErrors("builtin len() with no arguments is rejected",
                 "let y = len();",
                 true);
    expectErrors("builtin clock(1) is rejected",
                 "let t = clock(1);",
                 true);

    /* Nominal (class-typed) parameters: instances of the named
     * class (or UNKNOWN/dynamic values) pass; other classes and
     * primitives are rejected at the call site. */
    expectErrors("nominal param accepts instance of named class",
                 "class A {} func take(a: A) { return 1; } let x = take(new A());",
                 false);
    expectErrors("nominal param rejects instance of another class",
                 "class A {} class B {} func take(a: A) { return 1; } let x = take(new B());",
                 true);
    expectErrors("nominal param rejects primitive argument",
                 "class A {} func take(a: A) { return 1; } let x = take(42);",
                 true);
    expectErrors("nominal param stays permissive for unknown values",
                 "class A {} func take(a: A) { return 1; } func f() { return 1; } let x = take(f());",
                 false);
    expectErrors("nominal param accepts subclass instance",
                 "class B {} class S extends B {} func take(a: B) { return 1; } let x = take(new S());",
                 false);
    expectErrors("nominal param accepts grandchild instance",
                 "class B {} class M extends B {} class G extends M {} func take(a: B) { return 1; } let x = take(new G());",
                 false);
    expectErrors("nominal param rejects superclass instance",
                 "class B {} class S extends B {} func take(a: S) { return 1; } let x = take(new B());",
                 true);
    expectErrors("subclass return satisfies base annotation",
                 "class B {} class S extends B {} func f(): B { return new S(); }",
                 false);
    expectErrors("base return rejected for subclass annotation",
                 "class B {} class S extends B {} func f(): S { return new B(); }",
                 true);

    /* interpretAST wiring: ill-typed programs are refused before
     * execution, well-typed ones run. The OP_USE module pipeline
     * shares the same check step; it is covered by the script suite
     * (every std.lib import now passes through it). */
    expect("interpretAST refuses wrong-arity program",
           interpretAstResult("func f(a) { return a; } let x = f(1, 2);")
               == INTERPRET_COMPILE_ERROR);
    expect("interpretAST refuses return-type mismatch",
           interpretAstResult("func f() : int { return \"s\"; } let x = f();")
               == INTERPRET_COMPILE_ERROR);
    expect("interpretAST executes well-typed program",
           interpretAstResult("func f(a) { return a; } let x = f(1);")
               == INTERPRET_OK);
    expect("interpretAST executes class program",
           interpretAstResult("class R { func split(s) { return s; } } let r = R();")
               == INTERPRET_OK);

    setbuf(stdout, NULL);
    freeVM(&vm);
    printf("type_checker_test: %d run, %d failed\n", testsRun, testsFailed);
    return testsFailed == 0 ? 0 : 1;
}
