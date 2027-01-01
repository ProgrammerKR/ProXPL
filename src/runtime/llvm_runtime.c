// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

#include "../include/common.h"
#include "../include/value.h"
#include "../include/object.h"
#include "../include/memory.h"
#include "../include/vm.h" // For globals/strings table access if needed
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>

extern VM vm;

// Helper to wrap allocating a string from a constant C-string
Value prox_rt_const_string(const char* chars, int length) {
    if (!chars || length < 0) return OBJ_VAL(copyString("", 0));
    return OBJ_VAL(copyString(chars, length));
}

Value prox_rt_add(Value a, Value b) {
    if (IS_NUMBER(a) && IS_NUMBER(b)) {
        return NUMBER_VAL(AS_NUMBER(a) + AS_NUMBER(b));
    }
    
    if (IS_STRING(a) && IS_STRING(b)) {
        ObjString* sA = AS_STRING(a);
        ObjString* sB = AS_STRING(b);
        if (sA->length < 0 || sB->length < 0 || sA->length > (INT_MAX - 1) - sB->length) {
            fprintf(stderr, "Runtime Error: String length overflow in +\n");
            return NIL_VAL;
        }
        bool rooted = (vm.stackTop != NULL && vm.stackTop >= vm.stack && (vm.stackTop + 2) <= (vm.stack + STACK_MAX));
        if (rooted) {
            push(&vm, a);
            push(&vm, b);
        }
        int length = sA->length + sB->length;
        char* chars = ALLOCATE(&vm, char, (size_t)length + 1);
        memcpy(chars, sA->chars, (size_t)sA->length);
        memcpy(chars + sA->length, sB->chars, (size_t)sB->length);
        chars[length] = '\0';
        ObjString* res = takeString(chars, length);
        if (rooted) {
            pop(&vm);
            pop(&vm);
        }
        return OBJ_VAL(res);
    }
    
    fprintf(stderr, "Runtime Error: Invalid operands for +\n");
    return NIL_VAL;
}

Value prox_rt_sub(Value a, Value b) {
    if (IS_NUMBER(a) && IS_NUMBER(b)) {
        return NUMBER_VAL(AS_NUMBER(a) - AS_NUMBER(b));
    }
    fprintf(stderr, "Runtime Error: Invalid operands for -\n");
    return NIL_VAL;
}

Value prox_rt_mul(Value a, Value b) {
    if (IS_NUMBER(a) && IS_NUMBER(b)) {
        return NUMBER_VAL(AS_NUMBER(a) * AS_NUMBER(b));
    }
    fprintf(stderr, "Runtime Error: Invalid operands for *\n");
    return NIL_VAL;
}

Value prox_rt_div(Value a, Value b) {
    if (IS_NUMBER(a) && IS_NUMBER(b)) {
        double denom = AS_NUMBER(b);
        if (denom == 0.0) {
            fprintf(stderr, "Runtime Error: Division by zero.\n");
            return NIL_VAL;
        }
        return NUMBER_VAL(AS_NUMBER(a) / denom);
    }
    fprintf(stderr, "Runtime Error: Invalid operands for /\n");
    return NIL_VAL;
}

Value prox_rt_allocate(int64_t size) {
    (void)size;
    return OBJ_VAL(newDictionary());
}

void prox_rt_print(Value v) {
    printValue(v);
    printf("\n");
}
