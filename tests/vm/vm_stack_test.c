// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.
// --------------------------------------------------

/* vm_stack_test.c
 * Regression tests for push()/pop()/peek() hardening in src/runtime/vm.c.
 *
 * Historically, stack overflow/underflow in these helpers called
 * exit(1), killing the host process (and making the interpreter
 * unembeddable and unrecoverable). They must now report a runtime
 * error via runtimeError() and return a defined value instead.
 *
 * Build (from repo root, after `make`):
 *   gcc -Iinclude -Isrc -Isrc/pxcf/include -Isrc/pxcf/src \
 *       -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE \
 *       tests/vm/vm_stack_test.c \
 *       $(find build/obj -name '*.o' ! -name 'main.o') -lm -o /tmp/vm_stack_test
 */

#include <stdio.h>
#include <stdlib.h>

#include "value.h"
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

int main(void) {
    printf("vm_stack_test: push/pop/peek hardening tests\n");

    // NOTE: the GC/allocation layer still resolves through the global
    // `vm` (upstream issue #39), so this test exercises the global
    // instance rather than a freestanding VM.
    VM* local = &vm;
    initVM(local);
    local->hadRuntimeError = false;

    /* peek on an empty stack must yield nil, not read out of bounds. */
    expect("peek on empty stack yields nil", IS_NULL(peek(local, 0)));
    expect("peek far out of bounds yields nil", IS_NULL(peek(local, 1000)));
    expect("peek with negative distance yields nil", IS_NULL(peek(local, -1)));

    /* pop on an empty stack must not exit(1): it reports an error and
     * returns nil with the stack pointer unmoved. */
    int depthBefore = (int)(local->stackTop - local->stack);
    Value underflowed = pop(local);
    expect("pop underflow yields nil", IS_NULL(underflowed));
    expect("pop underflow sets hadRuntimeError", local->hadRuntimeError);
    expect("pop underflow leaves stack pointer unchanged",
           (int)(local->stackTop - local->stack) == depthBefore);

    /* Normal push/pop/peek round-trip. */
    local->hadRuntimeError = false;
    push(local, NUMBER_VAL(1.0));
    push(local, NUMBER_VAL(2.0));
    expect("peek(0) sees top", AS_NUMBER(peek(local, 0)) == 2.0);
    expect("peek(1) sees below top", AS_NUMBER(peek(local, 1)) == 1.0);
    expect("pop returns top", AS_NUMBER(pop(local)) == 2.0);
    expect("pop returns next", AS_NUMBER(pop(local)) == 1.0);
    expect("no error flag after balanced ops", !local->hadRuntimeError);

    /* Overflow: pushing STACK_MAX values succeeds; the next push must
     * report an error and drop the value instead of exiting. */
    for (int i = 0; i < STACK_MAX; i++) push(local, NUMBER_VAL((double)i));
    expect("stack accepts STACK_MAX values without error",
           (int)(local->stackTop - local->stack) == STACK_MAX && !local->hadRuntimeError);
    local->hadRuntimeError = false;
    push(local, NUMBER_VAL(999.0)); /* must not exit(1); must not write OOB */
    expect("push overflow sets hadRuntimeError", local->hadRuntimeError);
    expect("push overflow does not grow stack past STACK_MAX",
           (int)(local->stackTop - local->stack) <= STACK_MAX);

    freeVM(local);

    printf("vm_stack_test: %d run, %d failed\n", testsRun, testsFailed);
    return testsFailed == 0 ? 0 : 1;
}
