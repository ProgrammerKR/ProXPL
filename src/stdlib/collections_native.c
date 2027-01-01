// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-25  |  Upgraded: 2026-04-27
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.
// --------------------------------------------------

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "../../include/common.h"
#include "../../include/vm.h"
#include "../../include/value.h"
#include "../../include/object.h"
#include "../../include/memory.h"

extern VM vm;

static void defineModuleFn(ObjModule* module, const char* name, NativeFn fn) {
    ObjString* nameObj = copyString(name, (int)strlen(name));
    push(&vm, OBJ_VAL(nameObj));
    push(&vm, OBJ_VAL(newNative(fn)));
    tableSet(&module->exports, nameObj, peek(&vm, 0));
    pop(&vm);
    pop(&vm);
}

// Helper: push list item (avoids GC race)
static void list_append(ObjList* list, Value val) {
    if (list->capacity < list->count + 1) {
        int old = list->capacity;
        list->capacity = GROW_CAPACITY(old);
        list->items = GROW_ARRAY(&vm, Value, list->items, old, list->capacity);
    }
    list->items[list->count++] = val;
}

// ---------- map(list, fn) ----------
static Value native_col_map(int argCount, Value* args) {
    if (argCount < 2 || !IS_LIST(args[0])) return NIL_VAL;
    ObjList* src = AS_LIST(args[0]);
    Value fn = args[1];

    ObjList* result = newList();
    push(&vm, OBJ_VAL(result));

    for (int i = 0; i < src->count; i++) {
        Value item = src->items[i];
        Value mapped;

        if (IS_NATIVE(fn)) {
            mapped = AS_NATIVE(fn)(1, &item);
        } else {
            mapped = item;
        }

        push(&vm, mapped);
        list_append(result, mapped);
        pop(&vm);
    }

    return pop(&vm);
}

// ---------- filter(list, fn) ----------
static Value native_col_filter(int argCount, Value* args) {
    if (argCount < 2 || !IS_LIST(args[0])) return NIL_VAL;
    ObjList* src = AS_LIST(args[0]);
    Value fn = args[1];

    ObjList* result = newList();
    push(&vm, OBJ_VAL(result));

    for (int i = 0; i < src->count; i++) {
        Value item = src->items[i];
        bool keep = false;

        if (IS_NATIVE(fn)) {
            Value r = AS_NATIVE(fn)(1, &item);
            keep = IS_BOOL(r) ? AS_BOOL(r) : !IS_NIL(r);
        } else {
            keep = true; // passthrough (ProXPL closure called at higher level)
        }

        if (keep) list_append(result, item);
    }

    return pop(&vm);
}

// ---------- reduce(list, fn, initial) ----------
static Value native_col_reduce(int argCount, Value* args) {
    if (argCount < 3 || !IS_LIST(args[0])) return NIL_VAL;
    ObjList* src = AS_LIST(args[0]);
    Value fn  = args[1];
    Value acc = args[2];

    push(&vm, acc);
    for (int i = 0; i < src->count; i++) {
        if (IS_NATIVE(fn)) {
            Value pair[2] = { acc, src->items[i] };
            acc = AS_NATIVE(fn)(2, pair);
            pop(&vm);
            push(&vm, acc);
        }
    }

    return pop(&vm);
}

// ---------- flatten(list) ----------
static Value native_col_flatten(int argCount, Value* args) {
    if (argCount < 1 || !IS_LIST(args[0])) return NIL_VAL;
    ObjList* result = newList();
    push(&vm, OBJ_VAL(result));

    ObjList* src = AS_LIST(args[0]);
    for (int i = 0; i < src->count; i++) {
        Value item = src->items[i];
        if (IS_LIST(item)) {
            ObjList* inner = AS_LIST(item);
            for (int j = 0; j < inner->count; j++) {
                list_append(result, inner->items[j]);
            }
        } else {
            list_append(result, item);
        }
    }

    return pop(&vm);
}

// ---------- zip(a, b) -> list of [a[i], b[i]] ----------
static Value native_col_zip(int argCount, Value* args) {
    if (argCount < 2 || !IS_LIST(args[0]) || !IS_LIST(args[1])) return NIL_VAL;
    ObjList* a = AS_LIST(args[0]);
    ObjList* b = AS_LIST(args[1]);
    int n = a->count < b->count ? a->count : b->count;

    ObjList* result = newList();
    push(&vm, OBJ_VAL(result));

    for (int i = 0; i < n; i++) {
        ObjList* pair = newList();
        push(&vm, OBJ_VAL(pair));
        list_append(pair, a->items[i]);
        list_append(pair, b->items[i]);
        list_append(result, OBJ_VAL(pair));
        pop(&vm); // pair
    }

    return pop(&vm);
}

// ---------- range(start, stop, step) ----------
static Value native_col_range(int argCount, Value* args) {
    double start = 0, stop = 0, step = 1;
    if (argCount == 1 && IS_NUMBER(args[0])) {
        stop = AS_NUMBER(args[0]);
    } else if (argCount >= 2 && IS_NUMBER(args[0]) && IS_NUMBER(args[1])) {
        start = AS_NUMBER(args[0]);
        stop  = AS_NUMBER(args[1]);
        if (argCount >= 3 && IS_NUMBER(args[2])) step = AS_NUMBER(args[2]);
    } else {
        return NIL_VAL;
    }
    if (!isfinite(start) || !isfinite(stop) || !isfinite(step) || step == 0.0) {
        return NIL_VAL;
    }

    ObjList* result = newList();
    push(&vm, OBJ_VAL(result));

    const int maxSteps = 10000000;
    int steps = 0;
    if (step > 0) {
        for (double v = start; v < stop && steps < maxSteps; steps++) {
            list_append(result, NUMBER_VAL(v));
            double next = v + step;
            if (next <= v) break;
            v = next;
        }
    } else {
        for (double v = start; v > stop && steps < maxSteps; steps++) {
            list_append(result, NUMBER_VAL(v));
            double next = v + step;
            if (next >= v) break;
            v = next;
        }
    }

    return pop(&vm);
}

// ---------- slice(list, start, end) ----------
static Value native_col_slice(int argCount, Value* args) {
    if (argCount < 3 || !IS_LIST(args[0]) || !IS_NUMBER(args[1]) || !IS_NUMBER(args[2])) return NIL_VAL;
    ObjList* src = AS_LIST(args[0]);
    double rawStart = AS_NUMBER(args[1]);
    double rawEnd   = AS_NUMBER(args[2]);
    int start = (rawStart <= 0.0) ? 0 : (rawStart >= (double)src->count ? src->count : (int)rawStart);
    int end   = (rawEnd <= 0.0)   ? 0 : (rawEnd >= (double)src->count   ? src->count : (int)rawEnd);
    if (end < start) end = start;

    ObjList* result = newList();
    push(&vm, OBJ_VAL(result));
    for (int i = start; i < end; i++) list_append(result, src->items[i]);
    return pop(&vm);
}

// ---------- concat(a, b) ----------
static Value native_col_concat(int argCount, Value* args) {
    if (argCount < 2 || !IS_LIST(args[0]) || !IS_LIST(args[1])) return NIL_VAL;
    ObjList* a = AS_LIST(args[0]);
    ObjList* b = AS_LIST(args[1]);

    ObjList* result = newList();
    push(&vm, OBJ_VAL(result));
    for (int i = 0; i < a->count; i++) list_append(result, a->items[i]);
    for (int i = 0; i < b->count; i++) list_append(result, b->items[i]);
    return pop(&vm);
}

// ---------- sum(list) ----------
static Value native_col_sum(int argCount, Value* args) {
    if (argCount < 1) return NUMBER_VAL(0);
    if (IS_TENSOR(args[0])) {
        ObjTensor* tensor = AS_TENSOR(args[0]);
        double tensorTotal = 0;
        if (tensor->data != NULL) {
            for (int i = 0; i < tensor->size; i++) tensorTotal += tensor->data[i];
        }
        return NUMBER_VAL(tensorTotal);
    }
    if (!IS_LIST(args[0])) return NUMBER_VAL(0);
    ObjList* list = AS_LIST(args[0]);
    double total = 0;
    for (int i = 0; i < list->count; i++) {
        if (IS_NUMBER(list->items[i])) total += AS_NUMBER(list->items[i]);
    }
    return NUMBER_VAL(total);
}

// ---------- any(list, fn) ----------
static Value native_col_any(int argCount, Value* args) {
    if (argCount < 2 || !IS_LIST(args[0])) return BOOL_VAL(false);
    ObjList* list = AS_LIST(args[0]);
    Value fn = args[1];
    for (int i = 0; i < list->count; i++) {
        if (IS_NATIVE(fn)) {
            Value r = AS_NATIVE(fn)(1, &list->items[i]);
            if (IS_BOOL(r) && AS_BOOL(r)) return BOOL_VAL(true);
        }
    }
    return BOOL_VAL(false);
}

// ---------- all(list, fn) ----------
static Value native_col_all(int argCount, Value* args) {
    if (argCount < 2 || !IS_LIST(args[0])) return BOOL_VAL(false);
    ObjList* list = AS_LIST(args[0]);
    Value fn = args[1];
    for (int i = 0; i < list->count; i++) {
        if (IS_NATIVE(fn)) {
            Value r = AS_NATIVE(fn)(1, &list->items[i]);
            if (!IS_BOOL(r) || !AS_BOOL(r)) return BOOL_VAL(false);
        }
    }
    return BOOL_VAL(true);
}

// ---------- first(list) / last(list) ----------
static Value native_col_first(int argCount, Value* args) {
    if (argCount < 1 || !IS_LIST(args[0])) return NIL_VAL;
    ObjList* l = AS_LIST(args[0]);
    return l->count > 0 ? l->items[0] : NIL_VAL;
}

static Value native_col_last(int argCount, Value* args) {
    if (argCount < 1 || !IS_LIST(args[0])) return NIL_VAL;
    ObjList* l = AS_LIST(args[0]);
    return l->count > 0 ? l->items[l->count - 1] : NIL_VAL;
}

// ---------- count(list, val) ----------
static Value native_col_count(int argCount, Value* args) {
    if (argCount < 2 || !IS_LIST(args[0])) return NUMBER_VAL(0);
    ObjList* list = AS_LIST(args[0]);
    Value target = args[1];
    int count = 0;
    for (int i = 0; i < list->count; i++) {
        Value item = list->items[i];
        bool eq = false;
        if (IS_NUMBER(item) && IS_NUMBER(target)) eq = AS_NUMBER(item) == AS_NUMBER(target);
        else if (IS_BOOL(item) && IS_BOOL(target)) eq = AS_BOOL(item) == AS_BOOL(target);
        else if (IS_NIL(item) && IS_NIL(target)) eq = true;
        else if (IS_STRING(item) && IS_STRING(target)) {
            ObjString* sa = AS_STRING(item);
            ObjString* sb = AS_STRING(target);
            eq = (sa->length == sb->length) && (memcmp(sa->chars, sb->chars, (size_t)sa->length) == 0);
        }
        if (eq) count++;
    }
    return NUMBER_VAL((double)count);
}


// ---------- sort(list) ----------
// In-place ascending sort with a deterministic total order over values:
// null < false < true < numbers (NaN last) < strings (lexicographic)
// < all other objects (by identity).
// Recovered from PR #27, which added a native qsort-backed sort to
// replace the O(n^2) bubble sort in std/lib/collections.prox.

static int proxValueRank(Value v) {
    if (IS_NULL(v)) return 0;
    if (IS_BOOL(v)) return 1;
    if (IS_NUMBER(v)) return 2;
    if (IS_STRING(v)) return 3;
    return 4;
}

static int compareProxValues(const void* a, const void* b) {
    Value va = *(const Value*)a;
    Value vb = *(const Value*)b;
    int rankA = proxValueRank(va);
    int rankB = proxValueRank(vb);
    if (rankA != rankB) return rankA < rankB ? -1 : 1;

    switch (rankA) {
        case 0:
            return 0;
        case 1:
            return (AS_BOOL(va) == AS_BOOL(vb)) ? 0 : (AS_BOOL(va) ? 1 : -1);
        case 2: {
            double na = AS_NUMBER(va);
            double nb = AS_NUMBER(vb);
            bool aIsNaN = isnan(na);
            bool bIsNaN = isnan(nb);
            if (aIsNaN || bIsNaN) return (aIsNaN == bIsNaN) ? 0 : (aIsNaN ? 1 : -1);
            if (na < nb) return -1;
            if (na > nb) return 1;
            return 0;
        }
        case 3: {
            ObjString* sa = AS_STRING(va);
            ObjString* sb = AS_STRING(vb);
            int minLen = sa->length < sb->length ? sa->length : sb->length;
            int cmp = memcmp(sa->chars, sb->chars, (size_t)minLen);
            if (cmp != 0) return cmp;
            if (sa->length == sb->length) return 0;
            return sa->length < sb->length ? -1 : 1;
        }
        default: {
            uintptr_t pa = (uintptr_t)AS_OBJ(va);
            uintptr_t pb = (uintptr_t)AS_OBJ(vb);
            if (pa == pb) return 0;
            return pa < pb ? -1 : 1;
        }
    }
}

static int compareDoubles(const void* a, const void* b) {
    double na = *(const double*)a;
    double nb = *(const double*)b;
    bool aIsNaN = isnan(na);
    bool bIsNaN = isnan(nb);
    if (aIsNaN || bIsNaN) return (aIsNaN == bIsNaN) ? 0 : (aIsNaN ? 1 : -1);
    if (na < nb) return -1;
    if (na > nb) return 1;
    return 0;
}

static Value native_col_sort(int argCount, Value* args) {
    if (argCount < 1) return NIL_VAL;
    // ProXPL numeric literals ([3, 1, 2]) are tensors, not lists, so
    // accept both containers: lists sort by the value total order,
    // tensors sort their flattened numeric data ascending.
    if (IS_LIST(args[0])) {
        ObjList* list = AS_LIST(args[0]);
        if (list->count > 1) {
            qsort(list->items, (size_t)list->count, sizeof(Value), compareProxValues);
        }
        return args[0];
    }
    if (IS_TENSOR(args[0])) {
        ObjTensor* tensor = AS_TENSOR(args[0]);
        if (tensor->data != NULL && tensor->size > 1) {
            qsort(tensor->data, (size_t)tensor->size, sizeof(double), compareDoubles);
        }
        return args[0];
    }
    return NIL_VAL;
}

ObjModule* create_std_collections_module() {
    ObjString* name = copyString("std.native.collections", 22);
    push(&vm, OBJ_VAL(name));
    ObjModule* module = newModule(name);
    push(&vm, OBJ_VAL(module));

    defineModuleFn(module, "map",     native_col_map);
    defineModuleFn(module, "filter",  native_col_filter);
    defineModuleFn(module, "reduce",  native_col_reduce);
    defineModuleFn(module, "flatten", native_col_flatten);
    defineModuleFn(module, "zip",     native_col_zip);
    defineModuleFn(module, "range",   native_col_range);
    defineModuleFn(module, "slice",   native_col_slice);
    defineModuleFn(module, "concat",  native_col_concat);
    defineModuleFn(module, "sum",     native_col_sum);
    defineModuleFn(module, "any",     native_col_any);
    defineModuleFn(module, "all",     native_col_all);
    defineModuleFn(module, "first",   native_col_first);
    defineModuleFn(module, "last",    native_col_last);
    defineModuleFn(module, "count",   native_col_count);
    defineModuleFn(module, "sort",    native_col_sort);

    pop(&vm); // module
    pop(&vm); // name
    return module;
}
