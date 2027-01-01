// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

/*
 * ProXPL Standard Library - Type Conversion Module
 * Native C implementation of type conversion functions
 */

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "../include/common.h"
#include "../include/vm.h"
#include "../include/value.h"
#include "../include/object.h"

// to_int(value) - Convert to integer
static Value native_to_int(int argCount, Value* args) {
    if (argCount < 1) return NUMBER_VAL(0);
    
    if (IS_NUMBER(args[0])) {
        double d = AS_NUMBER(args[0]);
        if (!isfinite(d)) return NUMBER_VAL(0);
        return NUMBER_VAL(trunc(d));
    } else if (IS_STRING(args[0])) {
        const char* str = AS_CSTRING(args[0]);
        char* endptr = NULL;
        errno = 0;
        long long value = strtoll(str, &endptr, 10);
        if (endptr == str || errno == ERANGE) return NUMBER_VAL(0);
        return NUMBER_VAL((double)value);
    } else if (IS_BOOL(args[0])) {
        return NUMBER_VAL(AS_BOOL(args[0]) ? 1.0 : 0.0);
    }
    
    return NUMBER_VAL(0);
}

// to_float(value) - Convert to float
static Value native_to_float(int argCount, Value* args) {
    if (argCount < 1) return NUMBER_VAL(0.0);
    
    if (IS_NUMBER(args[0])) {
        return args[0];
    } else if (IS_STRING(args[0])) {
        const char* str = AS_CSTRING(args[0]);
        char* endptr = NULL;
        errno = 0;
        double value = strtod(str, &endptr);
        if (endptr == str || errno == ERANGE) return NUMBER_VAL(0.0);
        return NUMBER_VAL(value);
    } else if (IS_BOOL(args[0])) {
        return NUMBER_VAL(AS_BOOL(args[0]) ? 1.0 : 0.0);
    }
    
    return NUMBER_VAL(0.0);
}

// to_string(value) - Convert to string
static Value native_to_string(int argCount, Value* args) {
    if (argCount < 1) return OBJ_VAL(copyString("", 0));
    
    char buffer[256];
    
    if (IS_NUMBER(args[0])) {
        double num = AS_NUMBER(args[0]);
        if (isfinite(num) && num >= (double)INT64_MIN && num < 9223372036854775808.0 &&
            num == (double)(int64_t)num) {
            int64_t n = (int64_t)num;
            snprintf(buffer, sizeof(buffer), "%lld", (long long)n);
            return OBJ_VAL(copyString(buffer, (int)strlen(buffer)));
        } else {
            snprintf(buffer, sizeof(buffer), "%.15g", num);
        }
    } else if (IS_BOOL(args[0])) {
        snprintf(buffer, sizeof(buffer), "%s", AS_BOOL(args[0]) ? "true" : "false");
    } else if (IS_NIL(args[0])) { 
        snprintf(buffer, sizeof(buffer), "null");
    } else if (IS_STRING(args[0])) {
        return args[0];
    } else if (IS_LIST(args[0]) || IS_DICTIONARY(args[0]) || IS_TENSOR(args[0])) {
        char *rendered = valueToCString(args[0]);
        Value result = OBJ_VAL(copyString(rendered, (int)strlen(rendered)));
        free(rendered);
        return result;
    } else {
        snprintf(buffer, sizeof(buffer), "<object>");
    }
    
    return OBJ_VAL(copyString(buffer, (int)strlen(buffer)));
}

// to_bool(value) - Convert to boolean
static Value native_to_bool(int argCount, Value* args) {
    if (argCount < 1) return BOOL_VAL(false);
    
    if (IS_BOOL(args[0])) {
        return args[0];
    } else if (IS_NIL(args[0])) {
        return BOOL_VAL(false);
    } else if (IS_NUMBER(args[0])) {
        return BOOL_VAL(AS_NUMBER(args[0]) != 0);
    } else if (IS_STRING(args[0])) {
        return BOOL_VAL(AS_STRING(args[0])->length > 0);
    }
    
    return BOOL_VAL(true);
}

// to_hex(value) - Convert integer to hexadecimal string
static Value native_to_hex(int argCount, Value* args) {
    if (argCount < 1 || !IS_NUMBER(args[0])) {
        return OBJ_VAL(copyString("0x0", 3));
    }
    
    double d = AS_NUMBER(args[0]);
    uint32_t value = 0;
    if (isfinite(d) && d >= (double)INT64_MIN && d < 9223372036854775808.0) {
        value = (uint32_t)(int64_t)d;
    }
    char buffer[32];
    snprintf(buffer, sizeof(buffer), "0x%x", value);
    
    return OBJ_VAL(copyString(buffer, (int)strlen(buffer)));
}

// to_bin(value) - Convert integer to binary string
static Value native_to_bin(int argCount, Value* args) {
    if (argCount < 1 || !IS_NUMBER(args[0])) {
        return OBJ_VAL(copyString("0b0", 3));
    }
    
    double d = AS_NUMBER(args[0]);
    uint32_t uval = 0;
    if (isfinite(d) && d >= (double)INT64_MIN && d < 9223372036854775808.0) {
        uval = (uint32_t)(int64_t)d;
    }
    char buffer[66] = "0b"; 
    int pos = 2;
    
    if (uval == 0) {
        buffer[pos++] = '0';
    } else {
        int bits[32];
        int count = 0;
        
        while (uval > 0 && count < 32) {
            bits[count++] = (int)(uval & 1u);
            uval >>= 1;
        }
        
        for (int i = count - 1; i >= 0; i--) {
            buffer[pos++] = (char)('0' + bits[i]);
        }
    }
    
    buffer[pos] = '\0';
    return OBJ_VAL(copyString(buffer, pos));
}

// char_at(str, index) - Get character at index
static Value native_char_at(int argCount, Value* args) {
    if (argCount < 2 || !IS_STRING(args[0]) || !IS_NUMBER(args[1])) {
        return NULL_VAL; 
    }
    
    ObjString* str = AS_STRING(args[0]);
    double dIdx = AS_NUMBER(args[1]);
    if (!isfinite(dIdx) || dIdx < 0.0 || dIdx >= (double)str->length) {
        return NULL_VAL;
    }
    int index = (int)dIdx;
    
    char ch[2] = {str->chars[index], '\0'};
    return OBJ_VAL(copyString(ch, 1));
}

// len(value) - Get length of string or collection
// len(value) moved to stdlib_core.c

// Register all conversion functions with the VM
void register_convert_natives(VM* pVM) {
    defineNative(pVM, "to_int", native_to_int);
    defineNative(pVM, "to_float", native_to_float);
    defineNative(pVM, "to_number", native_to_float); // Alias for to_float
    defineNative(pVM, "to_string", native_to_string);
    defineNative(pVM, "to_bool", native_to_bool);
    defineNative(pVM, "to_hex", native_to_hex);
    defineNative(pVM, "to_bin", native_to_bin);
    defineNative(pVM, "char_at", native_char_at);
    // defineNative(pVM, "len", native_len); // Moved to stdlib_core.c
}

