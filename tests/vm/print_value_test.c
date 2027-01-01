/* print_value_test.c
 * Unit tests for valueToCString (src/runtime/value.c), the shared
 * renderer behind printValue and the to_string native.
 *
 * Covers scalar rendering (unchanged historical behavior),
 * recursive container rendering (list/dictionary/tensor), quoted
 * nested strings, and termination on self-referential lists.
 *
 * Build (from repo root, after `make`):
 *   gcc -Iinclude -Isrc -Isrc/pxcf/include -Isrc/pxcf/src \
 *       -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE \
 *       tests/vm/print_value_test.c \
 *       $(find build/obj -name '*.o' ! -name 'main.o') -lm -o /tmp/print_value_test
 * Also wired into tests/CMakeLists.txt when CMake is available.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "object.h"
#include "value.h"
#include "vm.h"

extern VM vm; /* global VM backing the convenience constructors */

static int testsRun = 0;
static int testsFailed = 0;

static void expectStr(const char* name, Value value, const char* want) {
    testsRun++;
    char* got = valueToCString(value);
    if (got != NULL && strcmp(got, want) == 0) {
        printf("ok   - %s\n", name);
    } else {
        testsFailed++;
        printf("FAIL - %s: got '%s' want '%s'\n", name, got != NULL ? got : "(null)", want);
    }
    free(got);
}

int main(void) {
    initVM(&vm);
    printf("print_value_test: valueToCString unit tests\n");

    /* Scalars keep their historical rendering. */
    expectStr("number renders plain", NUMBER_VAL(42), "42");
    expectStr("bool renders plain", BOOL_VAL(true), "true");
    expectStr("null renders plain", NULL_VAL, "null");
    expectStr("top-level string renders raw",
              OBJ_VAL(copyString("hi", 2)), "hi");

    /* Flat list with a quoted nested string. */
    ObjList* list = newList();
    push(&vm, OBJ_VAL(list));
    appendToList(list, NUMBER_VAL(1));
    appendToList(list, OBJ_VAL(copyString("two", 3)));
    appendToList(list, BOOL_VAL(true));
    expectStr("flat list", OBJ_VAL(list), "[1, \"two\", true]");

    /* Dictionary nested inside the list. */
    ObjDictionary* dict = newDictionary();
    push(&vm, OBJ_VAL(dict));
    tableSet(&dict->items, copyString("k", 1), NUMBER_VAL(9));
    appendToList(list, OBJ_VAL(dict));
    expectStr("nested dictionary", OBJ_VAL(list),
              "[1, \"two\", true, {\"k\": 9}]");

    /* 2x2 tensor renders as nested rows. */
    int dims[2] = {2, 2};
    double data[4] = {1, 2, 3, 4};
    ObjTensor* tensor = newTensor(2, dims, data);
    expectStr("2x2 tensor", OBJ_VAL(tensor), "[[1, 2], [3, 4]]");

    /* Empty containers. */
    expectStr("empty list", OBJ_VAL(newList()), "[]");
    expectStr("empty dictionary", OBJ_VAL(newDictionary()), "{}");

    /* Self-referential list must terminate via the depth cap. */
    ObjList* cyclic = newList();
    push(&vm, OBJ_VAL(cyclic));
    appendToList(cyclic, OBJ_VAL(cyclic));
    testsRun++;
    char* got = valueToCString(OBJ_VAL(cyclic));
    if (got != NULL && strstr(got, "...") != NULL) {
        printf("ok   - cyclic list terminates with depth cap\n");
    } else {
        testsFailed++;
        printf("FAIL - cyclic list terminates: got '%s'\n", got != NULL ? got : "(null)");
    }
    free(got);

    freeVM(&vm);
    printf("print_value_test: %d run, %d failed\n", testsRun, testsFailed);
    return testsFailed == 0 ? 0 : 1;
}
