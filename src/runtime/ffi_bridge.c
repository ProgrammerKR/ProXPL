// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <limits.h>

#include "../include/common.h"
#include "../include/object.h"
#include "../include/value.h"
#include "../include/ffi_bridge.h"

// Platform-specific includes for dynamic loading
#ifdef _WIN32
  #include <windows.h>
#else
  #include <dlfcn.h>
#endif

#ifdef USE_LIBFFI
  #include <ffi.h>
#endif

ObjForeign* loadForeign(ObjString* libraryPath, ObjString* symbolName) {
    if (!symbolName) return NULL;
    void* handle = NULL;
    void* symbol = NULL;

    const char* libName = libraryPath ? libraryPath->chars : NULL;
    const char* symName = symbolName->chars;

#ifdef _WIN32
    if (libName) {
        handle = (void*)LoadLibraryA(libName);
    } else {
        handle = (void*)GetModuleHandle(NULL);
    }
    
    if (!handle) {
        return NULL;
    }

    symbol = (void*)GetProcAddress((HMODULE)handle, symName);
    if (!symbol) {
        if (libName) FreeLibrary((HMODULE)handle);
        return NULL;
    }
#else
    if (libName) {
        if (strcmp(libName, "msvcrt.dll") == 0) {
            handle = dlopen("libc.so.6", RTLD_LAZY | RTLD_GLOBAL);
            if (!handle) handle = dlopen("libc.so", RTLD_LAZY | RTLD_GLOBAL);
            if (!handle) handle = dlopen("libSystem.B.dylib", RTLD_LAZY | RTLD_GLOBAL);
            if (!handle) handle = dlopen(NULL, RTLD_LAZY | RTLD_GLOBAL);
        } else {
            handle = dlopen(libName, RTLD_LAZY | RTLD_GLOBAL);
        }
    } else {
        handle = dlopen(NULL, RTLD_LAZY | RTLD_GLOBAL);
    }

    if (!handle) {
        return NULL;
    }

    symbol = dlsym(handle, symName);
    if (!symbol) {
        if (libName && strcmp(libName, "msvcrt.dll") != 0) dlclose(handle);
        return NULL;
    }
#endif

    return newForeign(symbolName, handle, symbol);
}

Value callForeign(ObjForeign* foreign, int argCount, Value* args) {
    if (!foreign || !foreign->function || argCount < 0) return NIL_VAL;
#ifndef USE_LIBFFI
    (void)args;
    printf("FFI not enabled in this build.\n");
    return NIL_VAL;
#else
    typedef union {
        int i;
        double d;
        char* p;
        long long l;
    } ArgStorage;

    ffi_type** argTypes = NULL;
    void** argValues = NULL;
    ArgStorage* storage = NULL;

    if (argCount > 0) {
        argTypes = (ffi_type**)malloc(sizeof(ffi_type*) * (size_t)argCount);
        argValues = (void**)malloc(sizeof(void*) * (size_t)argCount);
        storage = (ArgStorage*)malloc(sizeof(ArgStorage) * (size_t)argCount);
        if (!argTypes || !argValues || !storage) {
            free(argTypes);
            free(argValues);
            free(storage);
            return NIL_VAL;
        }
    }

    for (int i = 0; i < argCount; i++) {
        Value val = args[i];
        if (IS_NUMBER(val)) {
            double n = AS_NUMBER(val);
            if (isfinite(n) && n >= (double)INT_MIN && n <= (double)INT_MAX && (double)(int)n == n) {
               argTypes[i] = &ffi_type_sint;
               storage[i].i = (int)n;
               argValues[i] = &storage[i].i;
            } else {
               argTypes[i] = &ffi_type_double;
               storage[i].d = n;
               argValues[i] = &storage[i].d;
            }
        } else if (IS_STRING(val)) {
            argTypes[i] = &ffi_type_pointer;
            storage[i].p = AS_CSTRING(val);
            argValues[i] = &storage[i].p;
        } else if (IS_BOOL(val)) {
            argTypes[i] = &ffi_type_sint;
            storage[i].i = AS_BOOL(val) ? 1 : 0;
            argValues[i] = &storage[i].i;
        } else if (IS_NULL(val)) {
            argTypes[i] = &ffi_type_pointer;
            storage[i].p = NULL;
            argValues[i] = &storage[i].p;
        } else {
            argTypes[i] = &ffi_type_pointer;
            storage[i].p = (void*)AS_OBJ(val);
            argValues[i] = &storage[i].p;
        }
    }

    ffi_cif cif;
    ffi_arg retStorage = 0;
    ffi_status status = ffi_prep_cif(&cif, FFI_DEFAULT_ABI, (unsigned int)argCount, &ffi_type_sint, argTypes);
    
    if (status == FFI_OK) {
        ffi_call(&cif, FFI_FN(foreign->function), &retStorage, argValues);
        free(argTypes);
        free(argValues);
        free(storage);
        return NUMBER_VAL((double)(int)(ffi_sarg)retStorage);
    }
    
    free(argTypes);
    free(argValues);
    free(storage);
    return NIL_VAL;
#endif
}
