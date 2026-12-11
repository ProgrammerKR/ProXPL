// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

/*
 * ProXPL Standard Library - System Module
 * Native C implementation of system functions
 */

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h> // Required for time()

#include "common.h"
#include "vm.h"
#include "value.h"
#include "object.h"
#include "gc.h"

#ifdef _WIN32
  #include <windows.h>
  #define popen _popen
  #define pclose _pclose
#else
  #include <unistd.h>
#endif

// exit(code) - Exit program
static Value native_exit(int argCount, Value* args) {
    int code = 0;
    if (argCount > 0 && IS_NUMBER(args[0])) {
        double raw = AS_NUMBER(args[0]);
        if (isfinite(raw) && raw >= (double)INT_MIN && raw <= (double)INT_MAX) {
            code = (int)raw;
        }
    }
    exit(code);
    return NIL_VAL; // Never reached, but satisfies compiler
}

// env(name) - Get environment variable
static Value native_env(int argCount, Value* args) {
    if (argCount < 1 || !IS_STRING(args[0])) {
        return NIL_VAL;
    }
    
    const char* name = AS_CSTRING(args[0]);
    if (!name || name[0] == '\0') {
        return NIL_VAL;
    }
    const char* value = getenv(name);
    
    if (value) {
        return OBJ_VAL(copyString(value, (int)strlen(value)));
    }
    return NIL_VAL;
}

// platform() - Get platform name
static Value native_platform(int argCount, Value* args) {
    (void)argCount; (void)args;
#ifdef _WIN32
    return OBJ_VAL(copyString("Windows", 7));
#elif __APPLE__
    return OBJ_VAL(copyString("macOS", 5));
#elif __linux__
    return OBJ_VAL(copyString("Linux", 5));
#else
    return OBJ_VAL(copyString("Unknown", 7));
#endif
}

// version() - Get ProXPL version
static Value native_version(int argCount, Value* args) {
    (void)argCount; (void)args;
    const char* ver = "ProXPL " PROXPL_VERSION_STRING;
    return OBJ_VAL(copyString(ver, (int)strlen(ver)));
}

// exec(command) - Execute shell command
static Value native_exec(int argCount, Value* args) {
    if (argCount < 1 || !IS_STRING(args[0])) {
        return NIL_VAL;
    }
    
    const char* command = AS_CSTRING(args[0]);
    if (!command || command[0] == '\0') {
        return NIL_VAL;
    }
    FILE* pipe = popen(command, "r");
    if (!pipe) {
        return NIL_VAL;
    }
    
    char buffer[4096];
    char* result = (char*)malloc(1);
    if (!result) {
        pclose(pipe);
        return NIL_VAL;
    }
    result[0] = '\0';
    size_t totalLen = 0;
    
    while (fgets(buffer, sizeof(buffer), pipe) != NULL) {
        size_t len = strlen(buffer);
        if (len > (size_t)INT_MAX - totalLen - 1) {
            free(result);
            pclose(pipe);
            return NIL_VAL;
        }
        char* temp = (char*)realloc(result, totalLen + len + 1);
        if (!temp) {
            free(result);
            pclose(pipe);
            return NIL_VAL;
        }
        result = temp;
        memcpy(result + totalLen, buffer, len);
        totalLen += len;
        result[totalLen] = '\0';
    }
    
    pclose(pipe);
    
    Value output = OBJ_VAL(copyString(result, (int)totalLen));
    free(result);
    return output;
}

// time() - Get current timestamp in seconds since epoch
static Value native_time(int argCount, Value* args) {
    (void)argCount; (void)args;
    time_t now = time(NULL);
    return NUMBER_VAL((double)now);
}

// sleep(seconds) - Sleep for specified seconds  
static Value native_sleep(int argCount, Value* args) {
    if (argCount < 1 || !IS_NUMBER(args[0])) {
        return NIL_VAL;
    }
    
    double seconds = AS_NUMBER(args[0]);
    if (!isfinite(seconds) || seconds <= 0.0) {
        return NIL_VAL;
    }
    
#ifdef _WIN32
    double ms = seconds * 1000.0;
    if (ms > (double)MAXDWORD) ms = (double)MAXDWORD;
    Sleep((DWORD)ms);
#else
    unsigned int whole = (seconds >= (double)UINT_MAX) ? UINT_MAX : (unsigned int)seconds;
    sleep(whole);
#endif
    
    return NIL_VAL;
}

// gc() - Explicitly trigger garbage collection
static Value native_gc(int argCount, Value* args) {
    (void)argCount; (void)args;
    extern VM vm;
    collectGarbage(&vm);
    return NIL_VAL;
}

// Register all system functions with the VM
void register_system_natives(VM* pVM) {
    defineNative(pVM, "exit", native_exit);
    defineNative(pVM, "env", native_env);
    defineNative(pVM, "platform", native_platform);
    defineNative(pVM, "version", native_version);
    defineNative(pVM, "exec", native_exec);
    defineNative(pVM, "time", native_time);
    defineNative(pVM, "sleep", native_sleep);
    defineNative(pVM, "gc", native_gc);
}

