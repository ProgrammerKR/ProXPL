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

    return newForeign(symbolName, handle, symbol, NULL);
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

    /* Return-type guessing (see the ffi_prep_cif comment below for
     * the full rationale): the environment opt-in
     * PROXPL_FFI_DOUBLE_RETURN declares "this foreign call is a
     * floating-point C function", which switches BOTH the return
     * type and numeric argument marshalling to double for EVERY
     * foreign call in the process -- a
     * double-returning C function expects its double arguments in
     * FP registers, and the default integral heuristic would put
     * them in GP registers instead (pow(2, 10) reads garbage). */
    static int doubleReturnOptIn = -1;
    if (doubleReturnOptIn < 0) {
        const char* env = getenv("PROXPL_FFI_DOUBLE_RETURN");
        doubleReturnOptIn = (env != NULL && env[0] != '\0' && env[0] != '0') ? 1 : 0;
    }

    for (int i = 0; i < argCount; i++) {
        Value val = args[i];
        if (IS_NUMBER(val)) {
            double n = AS_NUMBER(val);
            if (!doubleReturnOptIn && isfinite(n) && n >= (double)INT_MIN && n <= (double)INT_MAX && (double)(int)n == n) {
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
    /* The foreign function's return type is not declared anywhere
     * in ProXPL's FFI surface (load_native passes only a symbol),
     * so the CIF must guess -- and the old guess, ffi_type_sint,
     * truncated every result through a C int: a 64-bit pointer
     * return (the common case: char*, malloc, factory functions)
     * lost its high half, and a double return was read as an
     * integer bit pattern. PR #27 flagged this; the fix landed
     * here chooses the return type per call shape instead:
     *
     *   - ffi_type_pointer: full-width return vector, reinterpreted
     *     as the signed integer the language layer has always
     *     received. Pointer-valued results round-trip losslessly
     *     through the language's NUMBER type (exact for values
     *     below 2^53, which covers user-space pointers in
     *     practice on all supported platforms) and integer results
     *     keep their previous meaning.
     *   - ffi_type_double: only when the call has no arguments
     *     that forced integer/pointer marshalling AND the caller
     *     asked for the raw double return via the
     *     PROXPL_FFI_DOUBLE_RETURN environment opt-in. (Kept
     *     opt-in: without a declared signature there is no way to
     *     know a no-arg call returns double rather than int, and
     *     guessing wrong corrupts the common cases instead.)
     *
     * Scripts that consumed the old int-truncated values for
     * pointer returns were already broken (the truncated value is
     * not a usable pointer); scripts consuming small int returns
     * observe identical values. */
    union { ffi_arg u; double d; } retStorage;
    retStorage.u = 0;
    ffi_type* retType = doubleReturnOptIn ? &ffi_type_double : &ffi_type_pointer;
    ffi_status status = ffi_prep_cif(&cif, FFI_DEFAULT_ABI, (unsigned int)argCount, retType, argTypes);

    if (status == FFI_OK) {
        /* Preserve the argument marshalling storage across the call:
         * ffi_call reads argValues synchronously, so freeing after
         * the call (as before) is still correct. */
        ffi_call(&cif, FFI_FN(foreign->function), &retStorage, argValues);
        free(argTypes);
        free(argValues);
        free(storage);
        if (doubleReturnOptIn) {
            return NUMBER_VAL(retStorage.d);
        }
        /* ffi_arg is unsigned full-width; cast through ffi_sarg so
         * negative int returns keep their sign. */
        return NUMBER_VAL((double)(ffi_sarg)retStorage.u);
    }
    
    free(argTypes);
    free(argValues);
    free(storage);
    return NIL_VAL;
#endif
}
