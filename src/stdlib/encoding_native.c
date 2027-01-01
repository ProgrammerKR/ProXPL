// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
// --------------------------------------------------

#include "../../include/object.h"
#include "../../include/value.h"
#include "../../include/vm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern VM vm;

static void defineModuleFn(ObjModule* module, const char* name, NativeFn fn) {
    ObjString* nameObj = copyString(name, (int)strlen(name));
    push(&vm, OBJ_VAL(nameObj));
    push(&vm, OBJ_VAL(newNative(fn)));
    tableSet(&module->exports, nameObj, peek(&vm, 0));
    pop(&vm);
    pop(&vm);
}

// The shared JSON engine in json_native.c (same parser/serializer
// as std.native.json, including tensor support). This module
// previously returned "{}" / null unconditionally (stub).
extern Value prox_json_parse_text(const char* text, int length);
extern Value prox_json_stringify_value(Value v);

static Value native_encoding_jsonEncode(int argCount, Value* args) {
    if (argCount < 1) return NULL_VAL;
    return prox_json_stringify_value(args[0]);
}

static Value native_encoding_jsonDecode(int argCount, Value* args) {
    if (argCount < 1 || !IS_STRING(args[0])) return NULL_VAL;
    ObjString* src = AS_STRING(args[0]);
    return prox_json_parse_text(src->chars, src->length);
}

ObjModule* create_std_encoding_module() {
    ObjString* name = copyString("std.native.encoding", 19);
    push(&vm, OBJ_VAL(name));
    ObjModule* module = newModule(name);
    push(&vm, OBJ_VAL(module));

    defineModuleFn(module, "jsonEncode", native_encoding_jsonEncode);
    defineModuleFn(module, "jsonDecode", native_encoding_jsonDecode);

    pop(&vm);
    pop(&vm);
    return module;
}
