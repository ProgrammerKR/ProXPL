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

static Value native_db_connect(int argCount, Value* args) {
    if (argCount != 1 || !IS_STRING(args[0])) {
        return NULL_VAL;
    }
    printf("[DB] Connected to %s\n", AS_CSTRING(args[0]));
    return NUMBER_VAL(1); // Dummy connection ID
}

static Value native_db_query(int argCount, Value* args) {
    if (argCount < 1 || !IS_STRING(args[0])) {
        return NULL_VAL;
    }
    printf("[DB] Executing query: %s\n", AS_CSTRING(args[0]));
    return NULL_VAL; // Dummy result
}

ObjModule* create_std_db_module() {
    ObjString* name = copyString("std.native.db", 13);
    push(&vm, OBJ_VAL(name));
    ObjModule* module = newModule(name);
    push(&vm, OBJ_VAL(module));

    defineModuleFn(module, "connect", native_db_connect);
    defineModuleFn(module, "query",   native_db_query);

    pop(&vm);
    pop(&vm);
    return module;
}
