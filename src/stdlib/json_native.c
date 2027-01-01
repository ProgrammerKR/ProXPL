// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-25
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.
// --------------------------------------------------

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../include/common.h"
#include "../../include/vm.h"
#include "../../include/value.h"
#include "../../include/object.h"
#include "../../include/memory.h"

extern VM vm;

// Helper to define native function in a module
static void defineModuleFn(ObjModule* module, const char* name, NativeFn function) {
    ObjString* nameObj = copyString(name, (int)strlen(name));
    push(&vm, OBJ_VAL(nameObj));
    push(&vm, OBJ_VAL(newNative(function)));
    tableSet(&module->exports, nameObj, peek(&vm, 0));
    pop(&vm);
    pop(&vm);
}

typedef struct {
    const char* p;
    const char* end;
    int depth;
    bool error;
} JsonParser;

static void json_skip_ws(JsonParser* jp) {
    while (jp->p < jp->end && (*jp->p == ' ' || *jp->p == '\t' || *jp->p == '\n' || *jp->p == '\r')) {
        jp->p++;
    }
}

static Value json_parse_value(JsonParser* jp);

static ObjString* json_parse_string_obj(JsonParser* jp) {
    if (jp->p >= jp->end || *jp->p != '"') { jp->error = true; return NULL; }
    jp->p++;
    size_t cap = 64, len = 0;
    char* buf = (char*)malloc(cap);
    if (!buf) { jp->error = true; return NULL; }

    while (jp->p < jp->end && *jp->p != '"') {
        unsigned char c = (unsigned char)*jp->p++;
        if (len + 4 >= cap) {
            cap *= 2;
            char* g = (char*)realloc(buf, cap);
            if (!g) { free(buf); jp->error = true; return NULL; }
            buf = g;
        }
        if (c == '\\') {
            if (jp->p >= jp->end) { free(buf); jp->error = true; return NULL; }
            char esc = *jp->p++;
            switch (esc) {
                case '"':  buf[len++] = '"'; break;
                case '\\': buf[len++] = '\\'; break;
                case '/':  buf[len++] = '/'; break;
                case 'b':  buf[len++] = '\b'; break;
                case 'f':  buf[len++] = '\f'; break;
                case 'n':  buf[len++] = '\n'; break;
                case 'r':  buf[len++] = '\r'; break;
                case 't':  buf[len++] = '\t'; break;
                case 'u': {
                    unsigned int cp = 0;
                    for (int k = 0; k < 4; k++) {
                        if (jp->p >= jp->end || !isxdigit((unsigned char)*jp->p)) {
                            free(buf); jp->error = true; return NULL;
                        }
                        char h = *jp->p++;
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= (unsigned int)(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= (unsigned int)(h - 'a' + 10);
                        else cp |= (unsigned int)(h - 'A' + 10);
                    }
                    if (cp <= 0x7F) {
                        buf[len++] = (char)cp;
                    } else if (cp <= 0x7FF) {
                        buf[len++] = (char)(0xC0 | (cp >> 6));
                        buf[len++] = (char)(0x80 | (cp & 0x3F));
                    } else {
                        buf[len++] = (char)(0xE0 | (cp >> 12));
                        buf[len++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        buf[len++] = (char)(0x80 | (cp & 0x3F));
                    }
                    break;
                }
                default:
                    free(buf); jp->error = true; return NULL;
            }
        } else {
            buf[len++] = (char)c;
        }
    }
    if (jp->p >= jp->end || *jp->p != '"') { free(buf); jp->error = true; return NULL; }
    jp->p++;
    buf[len] = '\0';
    ObjString* res = copyString(buf, (int)len);
    free(buf);
    return res;
}

static Value json_parse_value(JsonParser* jp) {
    json_skip_ws(jp);
    if (jp->p >= jp->end || jp->depth > 64) { jp->error = true; return NIL_VAL; }

    char c = *jp->p;
    if (c == 'n' && jp->end - jp->p >= 4 && memcmp(jp->p, "null", 4) == 0) {
        jp->p += 4;
        return NIL_VAL;
    }
    if (c == 't' && jp->end - jp->p >= 4 && memcmp(jp->p, "true", 4) == 0) {
        jp->p += 4;
        return BOOL_VAL(true);
    }
    if (c == 'f' && jp->end - jp->p >= 5 && memcmp(jp->p, "false", 5) == 0) {
        jp->p += 5;
        return BOOL_VAL(false);
    }
    if (c == '"') {
        ObjString* s = json_parse_string_obj(jp);
        return s ? OBJ_VAL(s) : NIL_VAL;
    }
    if (c == '[') {
        jp->p++;
        jp->depth++;
        ObjList* list = newList();
        push(&vm, OBJ_VAL(list));
        json_skip_ws(jp);
        if (jp->p < jp->end && *jp->p == ']') {
            jp->p++;
            jp->depth--;
            return pop(&vm);
        }
        while (jp->p < jp->end && !jp->error) {
            Value elem = json_parse_value(jp);
            if (jp->error) break;
            push(&vm, elem);
            if (list->capacity < list->count + 1) {
                int old = list->capacity;
                list->capacity = GROW_CAPACITY(old);
                list->items = GROW_ARRAY(&vm, Value, list->items, old, list->capacity);
            }
            list->items[list->count++] = elem;
            pop(&vm);
            json_skip_ws(jp);
            if (jp->p < jp->end && *jp->p == ',') { jp->p++; continue; }
            if (jp->p < jp->end && *jp->p == ']') { jp->p++; break; }
            jp->error = true;
            break;
        }
        jp->depth--;
        return jp->error ? (pop(&vm), NIL_VAL) : pop(&vm);
    }
    if (c == '{') {
        jp->p++;
        jp->depth++;
        ObjDictionary* dict = newDictionary();
        push(&vm, OBJ_VAL(dict));
        json_skip_ws(jp);
        if (jp->p < jp->end && *jp->p == '}') {
            jp->p++;
            jp->depth--;
            return pop(&vm);
        }
        while (jp->p < jp->end && !jp->error) {
            json_skip_ws(jp);
            ObjString* key = json_parse_string_obj(jp);
            if (!key) { jp->error = true; break; }
            push(&vm, OBJ_VAL(key));
            json_skip_ws(jp);
            if (jp->p >= jp->end || *jp->p != ':') { pop(&vm); jp->error = true; break; }
            jp->p++;
            Value val = json_parse_value(jp);
            if (jp->error) { pop(&vm); break; }
            push(&vm, val);
            tableSet(&dict->items, key, val);
            pop(&vm);
            pop(&vm);
            json_skip_ws(jp);
            if (jp->p < jp->end && *jp->p == ',') { jp->p++; continue; }
            if (jp->p < jp->end && *jp->p == '}') { jp->p++; break; }
            jp->error = true;
            break;
        }
        jp->depth--;
        return jp->error ? (pop(&vm), NIL_VAL) : pop(&vm);
    }
    if (c == '-' || isdigit((unsigned char)c)) {
        char* endptr = NULL;
        errno = 0;
        double d = strtod(jp->p, &endptr);
        if (endptr == jp->p || endptr > jp->end || errno == ERANGE) {
            jp->error = true;
            return NIL_VAL;
        }
        jp->p = endptr;
        return NUMBER_VAL(d);
    }
    jp->error = true;
    return NIL_VAL;
}

typedef struct {
    char* data;
    size_t len;
    size_t cap;
} JsonBuf;

static bool jbuf_append(JsonBuf* jb, const char* s, size_t n) {
    if (jb->len + n + 1 > jb->cap) {
        size_t next = jb->cap ? jb->cap * 2 : 128;
        while (next < jb->len + n + 1) next *= 2;
        char* g = (char*)realloc(jb->data, next);
        if (!g) return false;
        jb->data = g;
        jb->cap = next;
    }
    memcpy(jb->data + jb->len, s, n);
    jb->len += n;
    jb->data[jb->len] = '\0';
    return true;
}

static bool json_write_tensor(JsonBuf* jb, ObjTensor* t, int dim, int offset, int depth);

static bool json_write_value(JsonBuf* jb, Value v, int depth) {
    if (depth > 64) return jbuf_append(jb, "null", 4);
    if (IS_NULL(v) || IS_NIL(v)) return jbuf_append(jb, "null", 4);
    if (IS_BOOL(v)) return AS_BOOL(v) ? jbuf_append(jb, "true", 4) : jbuf_append(jb, "false", 5);
    if (IS_NUMBER(v)) {
        double d = AS_NUMBER(v);
        if (!isfinite(d)) return jbuf_append(jb, "null", 4);
        char buffer[64];
        int n = snprintf(buffer, sizeof(buffer), "%.14g", d);
        return jbuf_append(jb, buffer, (size_t)n);
    }
    if (IS_STRING(v)) {
        ObjString* s = AS_STRING(v);
        if (!jbuf_append(jb, "\"", 1)) return false;
        for (int i = 0; i < s->length; i++) {
            unsigned char c = (unsigned char)s->chars[i];
            switch (c) {
                case '"':  if (!jbuf_append(jb, "\\\"", 2)) return false; break;
                case '\\': if (!jbuf_append(jb, "\\\\", 2)) return false; break;
                case '\b': if (!jbuf_append(jb, "\\b", 2)) return false; break;
                case '\f': if (!jbuf_append(jb, "\\f", 2)) return false; break;
                case '\n': if (!jbuf_append(jb, "\\n", 2)) return false; break;
                case '\r': if (!jbuf_append(jb, "\\r", 2)) return false; break;
                case '\t': if (!jbuf_append(jb, "\\t", 2)) return false; break;
                default:
                    if (c < 0x20) {
                        char ubuf[7];
                        snprintf(ubuf, sizeof(ubuf), "\\u%04x", (unsigned int)c);
                        if (!jbuf_append(jb, ubuf, 6)) return false;
                    } else {
                        char ch = (char)c;
                        if (!jbuf_append(jb, &ch, 1)) return false;
                    }
                    break;
            }
        }
        return jbuf_append(jb, "\"", 1);
    }
    if (IS_LIST(v)) {
        ObjList* list = AS_LIST(v);
        if (!jbuf_append(jb, "[", 1)) return false;
        for (int i = 0; i < list->count; i++) {
            if (i > 0 && !jbuf_append(jb, ",", 1)) return false;
            if (!json_write_value(jb, list->items[i], depth + 1)) return false;
        }
        return jbuf_append(jb, "]", 1);
    }
    if (IS_DICTIONARY(v)) {
        ObjDictionary* dict = AS_DICTIONARY(v);
        if (!jbuf_append(jb, "{", 1)) return false;
        bool first = true;
        for (int i = 0; i < dict->items.capacity; i++) {
            Entry* entry = &dict->items.entries[i];
            if (entry->key == NULL) continue;
            if (!first && !jbuf_append(jb, ",", 1)) return false;
            first = false;
            if (!json_write_value(jb, OBJ_VAL(entry->key), depth + 1)) return false;
            if (!jbuf_append(jb, ":", 1)) return false;
            if (!json_write_value(jb, entry->value, depth + 1)) return false;
        }
        return jbuf_append(jb, "}", 1);
    }
    if (IS_TENSOR(v)) {
        ObjTensor* tensor = AS_TENSOR(v);
        return json_write_tensor(jb, tensor, 0, 0, depth);
    }
    return jbuf_append(jb, "\"[Object]\"", 10);
}

// Shape-aware tensor writer: dims nest as JSON arrays; elements go
// through json_write_value so number formatting (and non-finite ->
// null) matches scalar serialization exactly.
static bool json_write_tensor(JsonBuf* jb, ObjTensor* t, int dim, int offset, int depth) {
    if (t == NULL || t->data == NULL || t->size <= 0) {
        return jbuf_append(jb, "null", 4);
    }
    if (dim >= t->dimCount) {
        if (offset < 0 || offset >= t->size) return jbuf_append(jb, "null", 4);
        return json_write_value(jb, NUMBER_VAL(t->data[offset]), depth + 1);
    }
    int d = t->dims[dim];
    if (d < 0) d = 0;
    int stride = 1;
    for (int k = dim + 1; k < t->dimCount; k++) {
        int dd = t->dims[k];
        stride *= (dd < 0 ? 0 : dd);
    }
    if (!jbuf_append(jb, "[", 1)) return false;
    for (int i = 0; i < d; i++) {
        if (i > 0 && !jbuf_append(jb, ",", 1)) return false;
        if (!json_write_tensor(jb, t, dim + 1, offset + i * stride, depth)) return false;
    }
    return jbuf_append(jb, "]", 1);
}

// Shared JSON engine entry points (declared in encoding_native.c
// via extern, matching the stdlib_core.c convention). Other
// natives must reuse these instead of duplicating parse/write
// logic — the encoding module's previous stub ("{}"/null) is
// exactly the divergence this prevents.

// parse(text) -> Value (Map/List/Primitive) or Nil on invalid JSON
Value prox_json_parse_text(const char* text, int length) {
    if (text == NULL || length < 0) return NIL_VAL;
    JsonParser jp;
    jp.p = text;
    jp.end = text + length;
    jp.depth = 0;
    jp.error = false;
    Value res = json_parse_value(&jp);
    json_skip_ws(&jp);
    if (jp.error || jp.p != jp.end) return NIL_VAL;
    return res;
}

// stringify(val) -> String Value, or Nil if serialization fails
Value prox_json_stringify_value(Value v) {
    JsonBuf jb = {NULL, 0, 0};
    if (!json_write_value(&jb, v, 0) || !jb.data) {
        free(jb.data);
        return NIL_VAL;
    }
    ObjString* res = copyString(jb.data, (int)jb.len);
    free(jb.data);
    return OBJ_VAL(res);
}

static Value native_json_parse(int argCount, Value* args) {
    if (argCount < 1 || !IS_STRING(args[0])) return NIL_VAL;
    ObjString* src = AS_STRING(args[0]);
    return prox_json_parse_text(src->chars, src->length);
}

static Value native_json_stringify(int argCount, Value* args) {
    if (argCount < 1) return OBJ_VAL(copyString("", 0));
    return prox_json_stringify_value(args[0]);
}

ObjModule* create_std_json_module() {
    ObjString* name = copyString("std.native.json", 15);
    push(&vm, OBJ_VAL(name));
    ObjModule* module = newModule(name);
    push(&vm, OBJ_VAL(module));
    
    defineModuleFn(module, "parse", native_json_parse);
    defineModuleFn(module, "stringify", native_json_stringify);

    pop(&vm);
    pop(&vm);
    return module;
}
