// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2026-04-27
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.
// --------------------------------------------------

/*
 * ProXPL Standard Library - Buffer Module
 * Binary buffer: alloc, read/write bytes, hex dump.
 */

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../include/common.h"
#include "../../include/vm.h"
#include "../../include/value.h"
#include "../../include/object.h"

extern VM vm;

// Internal buffer structure stored inside ObjForeign->library pointer
typedef struct {
    uint8_t* data;
    int      size;
    int      capacity;
} ProxBuffer;

// Helper: create / resize
static ProxBuffer* buf_new(int capacity) {
    ProxBuffer* b = (ProxBuffer*)malloc(sizeof(ProxBuffer));
    if (!b) return NULL;
    b->data = (uint8_t*)calloc((size_t)capacity, 1);
    if (!b->data) {
        free(b);
        return NULL;
    }
    b->size = 0;
    b->capacity = capacity;
    return b;
}

static void buf_free_cb(void* ptr) {
    if (!ptr) return;
    ProxBuffer* b = (ProxBuffer*)ptr;
    free(b->data);
    free(b);
}

static ProxBuffer* asProxBuffer(Value val) {
    if (!IS_FOREIGN(val)) return NULL;
    ObjForeign* f = AS_FOREIGN(val);
    if (!f->name || strcmp(f->name->chars, "Buffer") != 0) return NULL;
    return (ProxBuffer*)f->library;
}

static void defineModuleFn(ObjModule* module, const char* name, NativeFn fn) {
    ObjString* nameObj = copyString(name, (int)strlen(name));
    push(&vm, OBJ_VAL(nameObj));
    push(&vm, OBJ_VAL(newNative(fn)));
    tableSet(&module->exports, nameObj, peek(&vm, 0));
    pop(&vm);
    pop(&vm);
}

// buffer.alloc(size) -> Buffer
static Value native_buf_alloc(int argCount, Value* args) {
    double raw = (argCount >= 1 && IS_NUMBER(args[0])) ? AS_NUMBER(args[0]) : 64.0;
    int sz = (raw >= 1.0 && raw <= (double)(64 * 1024 * 1024)) ? (int)raw : 64;
    if (sz <= 0) sz = 64;
    ProxBuffer* b = buf_new(sz);
    if (!b) return NIL_VAL;
    ObjString* tag = copyString("Buffer", 6);
    push(&vm, OBJ_VAL(tag));
    ObjForeign* f = newForeign(tag, (void*)b, NULL);
    f->finalizer = buf_free_cb;
    pop(&vm);
    return OBJ_VAL(f);
}

// buffer.write_byte(buf, byte) -> nil
static Value native_buf_write_byte(int argCount, Value* args) {
    if (argCount < 2 || !IS_NUMBER(args[1])) return NIL_VAL;
    ProxBuffer* b = asProxBuffer(args[0]);
    if (!b) return NIL_VAL;
    uint8_t byte = (uint8_t)((int64_t)AS_NUMBER(args[1]) & 0xFF);
    if (b->size >= b->capacity) {
        if (b->capacity > INT_MAX / 2) return NIL_VAL;
        int newCap = b->capacity > 0 ? b->capacity * 2 : 64;
        uint8_t* newData = (uint8_t*)realloc(b->data, (size_t)newCap);
        if (!newData) return NIL_VAL;
        b->data = newData;
        b->capacity = newCap;
    }
    b->data[b->size++] = byte;
    return NIL_VAL;
}

// buffer.read_byte(buf, index) -> number
static Value native_buf_read_byte(int argCount, Value* args) {
    if (argCount < 2 || !IS_NUMBER(args[1])) return NUMBER_VAL(-1);
    ProxBuffer* b = asProxBuffer(args[0]);
    if (!b) return NUMBER_VAL(-1);
    double rawIdx = AS_NUMBER(args[1]);
    if (rawIdx < 0.0 || rawIdx >= (double)b->size) return NUMBER_VAL(-1);
    int idx = (int)rawIdx;
    return NUMBER_VAL((double)b->data[idx]);
}

// buffer.size(buf) -> number
static Value native_buf_size(int argCount, Value* args) {
    if (argCount < 1) return NUMBER_VAL(0);
    ProxBuffer* b = asProxBuffer(args[0]);
    if (!b) return NUMBER_VAL(0);
    return NUMBER_VAL((double)b->size);
}

// buffer.write_string(buf, str) -> nil
static Value native_buf_write_str(int argCount, Value* args) {
    if (argCount < 2 || !IS_STRING(args[1])) return NIL_VAL;
    ProxBuffer* b = asProxBuffer(args[0]);
    if (!b) return NIL_VAL;
    ObjString* s = AS_STRING(args[1]);
    if (s->length <= 0) return NIL_VAL;
    if ((size_t)b->size + (size_t)s->length > (size_t)INT_MAX) return NIL_VAL;
    size_t needed = (size_t)b->size + (size_t)s->length;
    size_t newCap = b->capacity > 0 ? (size_t)b->capacity : 64;
    while (newCap < needed) {
        if (newCap > (size_t)(INT_MAX / 2)) { newCap = needed; break; }
        newCap *= 2;
    }
    if (newCap > (size_t)b->capacity) {
        uint8_t* newData = (uint8_t*)realloc(b->data, newCap);
        if (!newData) return NIL_VAL;
        b->data = newData;
        b->capacity = (int)newCap;
    }
    memcpy(b->data + b->size, s->chars, (size_t)s->length);
    b->size += s->length;
    return NIL_VAL;
}

// buffer.to_string(buf) -> string
static Value native_buf_to_string(int argCount, Value* args) {
    ProxBuffer* b = (argCount >= 1) ? asProxBuffer(args[0]) : NULL;
    if (!b || !b->data || b->size <= 0) return OBJ_VAL(copyString("", 0));
    return OBJ_VAL(copyString((const char*)b->data, b->size));
}

// buffer.hex_dump(buf) -> string  (like "48 65 6c 6c 6f")
static Value native_buf_hex_dump(int argCount, Value* args) {
    ProxBuffer* b = (argCount >= 1) ? asProxBuffer(args[0]) : NULL;
    if (!b || !b->data || b->size <= 0) return OBJ_VAL(copyString("", 0));

    if ((size_t)b->size > (size_t)(INT_MAX / 3)) return OBJ_VAL(copyString("", 0));
    size_t outLen = (size_t)b->size * 3 - 1;
    char* out = (char*)malloc(outLen + 1);
    if (!out) return OBJ_VAL(copyString("", 0));
    for (int i = 0; i < b->size; i++) {
        snprintf(out + (size_t)i * 3, 4, "%02x", b->data[i]);
        if (i < b->size - 1) out[(size_t)i * 3 + 2] = ' ';
    }
    out[outLen] = '\0';
    Value result = OBJ_VAL(copyString(out, (int)outLen));
    free(out);
    return result;
}

// buffer.clear(buf) -> nil
static Value native_buf_clear(int argCount, Value* args) {
    ProxBuffer* b = (argCount >= 1) ? asProxBuffer(args[0]) : NULL;
    if (!b) return NIL_VAL;
    if (b->data && b->capacity > 0) memset(b->data, 0, (size_t)b->capacity);
    b->size = 0;
    return NIL_VAL;
}

// buffer.slice(buf, start, length) -> string
static Value native_buf_slice(int argCount, Value* args) {
    if (argCount < 3 || !IS_NUMBER(args[1]) || !IS_NUMBER(args[2])) {
        return OBJ_VAL(copyString("", 0));
    }
    ProxBuffer* b = asProxBuffer(args[0]);
    if (!b || !b->data) return OBJ_VAL(copyString("", 0));
    double rawStart = AS_NUMBER(args[1]);
    double rawLen   = AS_NUMBER(args[2]);
    if (rawStart < 0.0) rawStart = 0.0;
    if (rawStart >= (double)b->size || rawLen <= 0.0) return OBJ_VAL(copyString("", 0));
    int start = (int)rawStart;
    int maxLen = b->size - start;
    int length = (rawLen >= (double)maxLen) ? maxLen : (int)rawLen;
    if (length <= 0) return OBJ_VAL(copyString("", 0));
    return OBJ_VAL(copyString((const char*)(b->data + start), length));
}

ObjModule* create_std_buffer_module() {
    ObjString* name = copyString("std.native.buffer", 17);
    push(&vm, OBJ_VAL(name));
    ObjModule* module = newModule(name);
    push(&vm, OBJ_VAL(module));

    defineModuleFn(module, "alloc",        native_buf_alloc);
    defineModuleFn(module, "write_byte",   native_buf_write_byte);
    defineModuleFn(module, "read_byte",    native_buf_read_byte);
    defineModuleFn(module, "size",         native_buf_size);
    defineModuleFn(module, "write_string", native_buf_write_str);
    defineModuleFn(module, "to_string",    native_buf_to_string);
    defineModuleFn(module, "hex_dump",     native_buf_hex_dump);
    defineModuleFn(module, "clear",        native_buf_clear);
    defineModuleFn(module, "slice",        native_buf_slice);

    pop(&vm); // module
    pop(&vm); // name
    return module;
}
