// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.
// Fixed LLVM and VM issues.
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <stdarg.h>
#include <stdlib.h> // Required for exit()
#include <math.h>
#include <limits.h>



#include "../include/common.h"
#include "../include/compiler.h"
#include "../include/debug.h"
#include "../include/object.h"
#include "../include/memory.h"
#include "../include/gc.h"
#include "../include/vm.h"
#include "../include/error_report.h"
#include "../include/ffi_bridge.h"
#include "../include/file_utils.h"
#include "../include/scanner.h"
#include "../include/parser.h"
#include "../include/optimizer.h"
#include "../include/type_checker.h"


VM vm;

static void resetStack(VM *pvm) {
  pvm->stackTop = pvm->stack;
  pvm->frameCount = 0;
  // CRITICAL FIX: Initialize stack to prevent reading uninitialized memory
  // Without this, NaN-boxed Values can have corrupted type tags from random bits
  for (int i = 0; i < STACK_MAX; i++) {
    pvm->stack[i] = NIL_VAL;
  }
}

void initVM(VM *pvm) { 
    resetStack(pvm);
    pvm->objects = NULL;
    pvm->openUpvalues = NULL;
    initGC(pvm); // CRITICAL: Initialize GC state
    initTable(&pvm->globals);
    initTable(&pvm->strings);
    pvm->source = NULL;
    pvm->sourceFiles = NULL;
    pvm->sourceCount = 0;
    pvm->sourceCapacity = 0;
    initImporter(&pvm->importer);
    pvm->initString = NULL;
    pvm->cliArgs = NULL;
    memset(pvm->activeContextStack, 0, sizeof(pvm->activeContextStack));
    pvm->activeContextCount = 0;
    pvm->hasExceptionJump = false;
    pvm->hadRuntimeError = false;
    memset(&pvm->metrics, 0, sizeof(pvm->metrics));
    pvm->initString = copyString("init", 4);
    pvm->cliArgs = newList(); 
}

void freeVM(VM *pvm) {
  if (pvm->metrics.profileMode) {
      printf("\n--- ProXPL VM Profile ---\n");
      printf("Instructions Executed : %zu\n", pvm->metrics.instructionsExecuted);
      printf("Function Calls        : %zu\n", pvm->metrics.functionCalls);
      printf("GC Cycles             : %zu\n", pvm->metrics.gcCycles);
      printf("Total GC Pause        : %.6f seconds\n", pvm->metrics.totalGCPause);
      printf("-------------------------\n");
  }

  freeTable(&pvm->globals);
  freeTable(&pvm->strings);
  freeImporter(&pvm->importer);
  pvm->initString = NULL; // CRITICAL: Prevent use-after-free
  freeObjects(pvm);
  
  if (pvm->sourceFiles != NULL) {
      for (int i = 0; i < pvm->sourceCount; i++) {
          free(pvm->sourceFiles[i]);
      }
      free(pvm->sourceFiles);
      pvm->sourceFiles = NULL;
      pvm->sourceCount = 0;
      pvm->sourceCapacity = 0;
  }
}

void trackSource(VM* pvm, char* source) {
    if (pvm->sourceCount + 1 > pvm->sourceCapacity) {
        int oldCapacity = pvm->sourceCapacity;
        pvm->sourceCapacity = oldCapacity < 8 ? 8 : oldCapacity * 2;
        char** grown = (char**)realloc(pvm->sourceFiles, sizeof(char*) * pvm->sourceCapacity);
        if (!grown) {
            // Allocation failure is unrecoverable here (no error channel
            // in this API), but fail explicitly instead of dereferencing
            // NULL on the next line.
            fprintf(stderr, "Fatal Error: Out of memory tracking source file.\n");
            exit(1);
        }
        pvm->sourceFiles = grown;
    }
    pvm->sourceFiles[pvm->sourceCount++] = source;
}

// Resolver literal-pattern equality: numbers/strings/bools by
// value, nil matches nil, anything else by identity.
static bool patternLiteralEquals(Value a, Value b) {
    if (IS_NUMBER(a) && IS_NUMBER(b)) return AS_NUMBER(a) == AS_NUMBER(b);
    if (IS_STRING(a) && IS_STRING(b)) {
        ObjString* sa = AS_STRING(a);
        ObjString* sb = AS_STRING(b);
        return sa->length == sb->length &&
               memcmp(sa->chars, sb->chars, (size_t)sa->length) == 0;
    }
    if (IS_BOOL(a) && IS_BOOL(b)) return AS_BOOL(a) == AS_BOOL(b);
    if (IS_NIL(a) && IS_NIL(b)) return true;
    return a == b;
}

// Runtime Error Helper
// Unwinds to the innermost matching exception handler and pushes
// `exception` as the value OP_CATCH binds to the catch variable.
// Returns true when a handler caught it; with the run loop's setjmp
// armed this longjmps there and never returns. Shared by
// runtimeError (message string) and OP_THROW (thrown value).
static bool raiseException(VM* pvm, Value exception) {
  // Search for an exception handler in the call stack
  for (int i = pvm->frameCount - 1; i >= 0; i--) {
      CallFrame* frame = &pvm->frames[i];
      ObjFunction* function = frame->closure->function;
      size_t instruction = (frame->ip > function->chunk.code)
          ? (size_t)(frame->ip - function->chunk.code - 1)
          : 0;

      // Check if instruction falls in any handler range
      for (int h = 0; h < function->chunk.exceptionHandlers.count; h++) {
          ExceptionHandler* handler = &function->chunk.exceptionHandlers.handlers[h];
          if (instruction >= handler->start_ip && instruction < handler->end_ip) {
              Value* newTop = (handler->stack_depth >= 0)
                  ? (frame->slots + handler->stack_depth)
                  : (frame->slots + 1 + function->arity);
              if (newTop < frame->slots) newTop = frame->slots;
              if (newTop >= pvm->stack + STACK_MAX) newTop = pvm->stack + STACK_MAX - 1;

              closeUpvalues(pvm, newTop);

              // Found a handler! Unwind stack to this frame.
              pvm->frameCount = i + 1;
              pvm->stackTop = newTop;
              
              // Set IP to handler
              frame->ip = function->chunk.code + handler->handler_ip;
              
              // Push error message as a string
              push(pvm, exception);
              if (pvm->hasExceptionJump) {
                  longjmp(pvm->exceptionJump, 1);
              }
              return true;
          }
      }
  }
  return false;
}

void runtimeError(VM* pvm, const char* format, ...) {
  char message[1024];
  va_list args;
  va_start(args, format);
  vsnprintf(message, sizeof(message), format, args);
  va_end(args);

  pvm->hadRuntimeError = true;

  // Copying the message allocates a string, and allocateString()
  // roots it with push(). At a FULL stack that push overflows back
  // into runtimeError -> copyString -> ... (infinite recursion,
  // stack-overflow crash: the vm_stack_test overflow case).
  // Guarantee one slot of headroom by temporarily dropping the
  // top value; it is restored if no handler claims the exception
  // (handler paths reset stackTop themselves).
  bool droppedTop = false;
  if (pvm->stackTop >= pvm->stack + STACK_MAX) {
      pvm->stackTop--;
      droppedTop = true;
  }
  bool caught = raiseException(pvm, OBJ_VAL(copyString(message, (int)strlen(message))));
  if (caught) {
      return;
  }
  if (droppedTop) {
      pvm->stackTop++;
  }


  // No handler found, print trace
  if (pvm->frameCount == 0) {
    fprintf(stderr, "%s\n", message);
    pvm->activeContextCount = 0;
    closeUpvalues(pvm, pvm->stack);
    resetStack(pvm);
    return;
  }

  CallFrame* frame = &pvm->frames[pvm->frameCount - 1];
  ObjFunction* function = frame->closure->function;
  size_t instruction = (frame->ip > function->chunk.code)
      ? (size_t)(frame->ip - function->chunk.code - 1)
      : 0;
  int line = (function->chunk.lines != NULL && instruction < (size_t)function->chunk.count)
      ? function->chunk.lines[instruction]
      : 0;

  reportRuntimeError(pvm->source, line, message);

  for (int i = pvm->frameCount - 1; i >= 0; i--) {
    CallFrame* f = &pvm->frames[i];
    ObjFunction* fn = f->closure->function;
    size_t inst = (f->ip > fn->chunk.code) ? (size_t)(f->ip - fn->chunk.code - 1) : 0;
    int fLine = (fn->chunk.lines != NULL && inst < (size_t)fn->chunk.count) ? fn->chunk.lines[inst] : 0;
    fprintf(stderr, "  [line %d] in ", fLine);
    if (fn->name == NULL) {
      fprintf(stderr, "script\n");
    } else {
      fprintf(stderr, "%s()\n", fn->name->chars);
    }
  }

  pvm->activeContextCount = 0;
  closeUpvalues(pvm, pvm->stack);
  resetStack(pvm);
}

void push(VM* pvm, Value value) {
  if (pvm->stackTop >= pvm->stack + STACK_MAX) {
      // NOTE: Most stack checks now happen via the PUSH macro in run()
      // to allow recoverable errors. This function remains for external use.
      // Route through runtimeError() instead of exit(1): if a try handler
      // is active it longjmps there and never returns here; otherwise the
      // stack is reset, hadRuntimeError is set, and the value is dropped
      // rather than corrupting memory or killing the host process.
      // (runtimeError's own push of the error message is safe: it first
      // resets stackTop to at most stack + STACK_MAX - 1.)
      runtimeError(pvm, "Stack overflow.");
      return;
  }
  *pvm->stackTop = value;
  pvm->stackTop++;
}

Value pop(VM* pvm) {
  if (pvm->stackTop <= pvm->stack) {
      // Recoverable: report and yield nil instead of terminating the
      // process. Callers that pop speculatively (stdlib natives) get a
      // defined value; hadRuntimeError marks the failure.
      runtimeError(pvm, "Stack underflow.");
      return NIL_VAL;
  }
  pvm->stackTop--;
  return *pvm->stackTop;
}

Value peek(VM* pvm, int distance) {
  // Defensive bounds check: malformed bytecode paths and speculative
  // pops must never read outside the value stack. Valid programs
  // always peek within bounds, so the nil fallback is unreachable
  // for compiler-generated code (which the bytecode verifier checks).
  if (distance < 0 || pvm->stackTop - 1 - distance < pvm->stack) {
      return NIL_VAL;
  }
  return pvm->stackTop[-1 - distance];
}

bool isFalsey(Value value) {
  return IS_NULL(value) || (IS_BOOL(value) && !AS_BOOL(value));
}

static bool performTensorArithmetic(VM* pvm, char op) {
    Value bVal = peek(pvm, 0);
    Value aVal = peek(pvm, 1);
    
    // Case 1: Tensor op Tensor
    if (IS_TENSOR(aVal) && IS_TENSOR(bVal)) {
        ObjTensor* a = AS_TENSOR(aVal);
        ObjTensor* b = AS_TENSOR(bVal);
        
        // Element-wise arithmetic requires matching size
        if (a->size != b->size) {
            runtimeError(pvm, "Tensor size mismatch: %d vs %d.", a->size, b->size);
            return true;
        }
        
        if (a->dimCount != b->dimCount) {
             runtimeError(pvm, "Tensor rank mismatch.");
             return true;
        }
        for (int i=0; i<a->dimCount; i++) {
             if (a->dims[i] != b->dims[i]) {
                 runtimeError(pvm, "Tensor dimension mismatch at axis %d: %d vs %d.", i, a->dims[i], b->dims[i]);
                 return true;
             }
        }
        
        ObjTensor* res = newTensor(a->dimCount, a->dims, NULL);
        push(pvm, OBJ_VAL(res)); 
        
        switch (op) {
            case '+': for (int i = 0; i < a->size; i++) res->data[i] = a->data[i] + b->data[i]; break;
            case '-': for (int i = 0; i < a->size; i++) res->data[i] = a->data[i] - b->data[i]; break;
            case '*': for (int i = 0; i < a->size; i++) res->data[i] = a->data[i] * b->data[i]; break;
            case '/':
                for (int i = 0; i < a->size; i++) {
                    if (b->data[i] == 0) {
                        pop(pvm); // res
                        runtimeError(pvm, "Tensor division by zero.");
                        return true;
                    }
                    res->data[i] = a->data[i] / b->data[i];
                }
                break;
        }
        
        Value resVal = pop(pvm);
        pop(pvm); // b
        pop(pvm); // a
        push(pvm, resVal);
        return true;
    }
    
    // Case 2: Tensor op Scalar
    if (IS_TENSOR(aVal) && IS_NUMBER(bVal)) {
        ObjTensor* a = AS_TENSOR(aVal);
        double b = AS_NUMBER(bVal);
        
        ObjTensor* res = newTensor(a->dimCount, a->dims, NULL);
        push(pvm, OBJ_VAL(res));
        
        switch (op) {
            case '+': for (int i = 0; i < a->size; i++) res->data[i] = a->data[i] + b; break;
            case '-': for (int i = 0; i < a->size; i++) res->data[i] = a->data[i] - b; break;
            case '*': for (int i = 0; i < a->size; i++) res->data[i] = a->data[i] * b; break;
            case '/':
                if (b == 0) {
                    pop(pvm); // res
                    runtimeError(pvm, "Division by zero.");
                    return true;
                }
                for (int i = 0; i < a->size; i++) res->data[i] = a->data[i] / b; 
                break;
        }
        Value resVal = pop(pvm);
        pop(pvm); pop(pvm); push(pvm, resVal);
        return true;
    }
    
    // Case 3: Scalar op Tensor
    if (IS_NUMBER(aVal) && IS_TENSOR(bVal)) {
        double a = AS_NUMBER(aVal);
        ObjTensor* b = AS_TENSOR(bVal);
        
        ObjTensor* res = newTensor(b->dimCount, b->dims, NULL);
        push(pvm, OBJ_VAL(res));
        
        switch (op) {
            case '+': for (int i = 0; i < b->size; i++) res->data[i] = a + b->data[i]; break;
            case '-': for (int i = 0; i < b->size; i++) res->data[i] = a - b->data[i]; break;
            case '*': for (int i = 0; i < b->size; i++) res->data[i] = a * b->data[i]; break;
            case '/':
                for (int i = 0; i < b->size; i++) {
                    if (b->data[i] == 0) {
                        pop(pvm); // res
                        runtimeError(pvm, "Division by zero.");
                        return true;
                    }
                    res->data[i] = a / b->data[i];
                }
                break;
        }
        Value resVal = pop(pvm);
        pop(pvm); pop(pvm); push(pvm, resVal);
        return true;
    }

    return false;
}

static void concatenate(VM* pvm) {
  ObjString* b = AS_STRING(peek(pvm, 0));
  ObjString* a = AS_STRING(peek(pvm, 1));

  int length = a->length + b->length;
  char* chars = ALLOCATE(pvm, char, length + 1);
  memcpy(chars, a->chars, a->length);
  memcpy(chars + a->length, b->chars, b->length);
  chars[length] = '\0';

  // a and b are still on stack, so they are rooted
  ObjString* result = takeString(chars, length);
  
  // Now we can safely replace a and b with the result
  pvm->stackTop[-2] = OBJ_VAL(result);
  pvm->stackTop--;
}

static bool resolveContextualMethod(VM* pvm, ObjString* name, Value* result) {
    for (int i = pvm->activeContextCount - 1; i >= 0; i--) {
        ObjContext* context = pvm->activeContextStack[i];
        
        // Iterating Table manually as we don't have a tableIterator helper
        for (int j = 0; j < context->layers.capacity; j++) {
            Entry* entry = &context->layers.entries[j];
            if (entry->key == NULL) continue;
            if (IS_BOOL(entry->value)) continue; // Tombstone
            
            ObjLayer* layer = AS_LAYER(entry->value);
            if (tableGet(&layer->methods, name, result)) {
                return true;
            }
        }
    }
    return false;
}

static inline bool doubleToIntChecked(double d, int* out) {
    if (!isfinite(d) || d < (double)INT_MIN || d > (double)INT_MAX) return false;
    *out = (int)d;
    return true;
}

static inline bool doubleToBitU32Checked(double d, uint32_t* out) {
    if (!isfinite(d)) return false;
    double rem = fmod(trunc(d), 4294967296.0);
    int64_t v = (int64_t)rem;
    *out = (uint32_t)v;
    return true;
}

static inline double u32ToSignedDouble(uint32_t u) {
    int32_t s = 0;
    memcpy(&s, &u, sizeof(s));
    return (double)s;
}

static inline bool doubleToInt64Checked(double d, int64_t* out) {
    if (!isfinite(d) || d < -9223372036854775808.0 || d >= 9223372036854775808.0) return false;
    *out = (int64_t)d;
    return true;
}

static inline bool checkInstanceOperator(VM* pvm, Value receiver, const char* opName) {
    (void)pvm;
    if (!IS_INSTANCE(receiver)) return false;
    ObjInstance* instance = AS_INSTANCE(receiver);
    ObjString* opStr = copyString(opName, (int)strlen(opName));
    Value method;
    return tableGet(&instance->klass->methods, opStr, &method);
}

static Value valueToObjString(Value val) {
    if (IS_STRING(val)) return val;
    if (IS_BOOL(val)) {
        return AS_BOOL(val) ? OBJ_VAL(copyString("true", 4)) : OBJ_VAL(copyString("false", 5));
    }
    if (IS_NIL(val)) {
        return OBJ_VAL(copyString("null", 4));
    }
    if (IS_NUMBER(val)) {
        char buffer[64];
        double num = AS_NUMBER(val);
        int64_t inum = 0;
        if (doubleToInt64Checked(num, &inum) && num == (double)inum) {
            snprintf(buffer, sizeof(buffer), "%lld", (long long)inum);
        } else {
            snprintf(buffer, sizeof(buffer), "%.14g", num);
        }
        return OBJ_VAL(copyString(buffer, (int)strlen(buffer)));
    }
    if (IS_INSTANCE(val)) {
        ObjInstance* inst = AS_INSTANCE(val);
        char buffer[128];
        snprintf(buffer, sizeof(buffer), "<instance %s>", inst->klass->name ? inst->klass->name->chars : "Object");
        return OBJ_VAL(copyString(buffer, (int)strlen(buffer)));
    }
    return OBJ_VAL(copyString("<object>", 8));
}

static InterpretResult runExImpl(VM* pvm, int targetFrameCount);

static InterpretResult runEx(VM* pvm, int targetFrameCount) {
    jmp_buf prevJump;
    memcpy(&prevJump, &pvm->exceptionJump, sizeof(jmp_buf));
    bool prevHasJump = pvm->hasExceptionJump;
    pvm->hasExceptionJump = true;
    InterpretResult res = runExImpl(pvm, targetFrameCount);
    memcpy(&pvm->exceptionJump, &prevJump, sizeof(jmp_buf));
    pvm->hasExceptionJump = prevHasJump;
    return res;
}

static InterpretResult runExImpl(VM* pvm, int targetFrameCount) {
  CallFrame* frame = &pvm->frames[pvm->frameCount - 1];
  
  /* REGISTER CACHING: Keep the most accessed pointers in local variables.
   * This is a massive ROI optimization as it avoids dereferencing pvm->stackTop
   * and frame->ip for every single push/pop/read operation. */
  register uint8_t* ip = frame->ip;
  register Value* stackTop = pvm->stackTop;

#define READ_BYTE() (*ip++)
#define READ_SHORT() (ip += 2, (uint16_t)((ip[-2] << 8) | ip[-1]))
#define READ_CONSTANT() (frame->closure->function->chunk.constants.values[READ_BYTE()])
#define READ_STRING() AS_STRING(READ_CONSTANT())

#define PUSH(value) \
    do { \
        Value _v = (value); \
        if (stackTop >= pvm->stack + STACK_MAX) { \
            pvm->stackTop = stackTop; frame->ip = ip; \
            runtimeError(pvm, "Stack overflow."); \
            return INTERPRET_RUNTIME_ERROR; \
        } \
        *stackTop++ = _v; \
    } while (false)

/* Sync local registers back to the VM structure (call before calling C functions) */
#define STORE_FRAME() (frame->ip = ip, pvm->stackTop = stackTop)
/* Load local registers from the VM structure (call after returning from C functions) */
#define LOAD_FRAME()  (frame = &pvm->frames[pvm->frameCount - 1], \
                       ip = frame->ip, stackTop = pvm->stackTop)

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4611)
#endif
  if (setjmp(pvm->exceptionJump) != 0) {
      // Exception caught and unwound. Reload local frame registers.
      LOAD_FRAME();
  }
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#ifdef __GNUC__
  #define DISPATCH() do { if (pvm->metrics.profileMode) pvm->metrics.instructionsExecuted++; goto *dispatch_table[*ip++]; } while(0)
  
  #pragma GCC diagnostic push
  #pragma GCC diagnostic ignored "-Woverride-init"
  static void* dispatch_table[256] = {
      [0 ... 255] = &&trap,
      [OP_CONSTANT] = &&DO_OP_CONSTANT,
      [OP_CONSTANT_LONG] = &&DO_OP_CONSTANT_LONG,
      [OP_NOP] = &&DO_OP_NOP,
      [OP_NIL] = &&DO_OP_NIL,
      [OP_TRUE] = &&DO_OP_TRUE,
      [OP_FALSE] = &&DO_OP_FALSE,
      [OP_POP] = &&DO_OP_POP,
      [OP_DUP] = &&DO_OP_DUP,
      [OP_BUILD_LIST] = &&DO_OP_BUILD_LIST,
      [OP_BUILD_MAP] = &&DO_OP_BUILD_MAP,
      [OP_GET_INDEX] = &&DO_OP_GET_INDEX,
      [OP_SET_INDEX] = &&DO_OP_SET_INDEX,
      [OP_GET_LOCAL] = &&DO_OP_GET_LOCAL,
      [OP_GET_LOCAL_0] = &&DO_OP_GET_LOCAL_0,
      [OP_GET_LOCAL_1] = &&DO_OP_GET_LOCAL_1,
      [OP_GET_LOCAL_2] = &&DO_OP_GET_LOCAL_2,
      [OP_GET_LOCAL_3] = &&DO_OP_GET_LOCAL_3,
      [OP_SET_LOCAL] = &&DO_OP_SET_LOCAL,
      [OP_SET_LOCAL_0] = &&DO_OP_SET_LOCAL_0,
      [OP_SET_LOCAL_1] = &&DO_OP_SET_LOCAL_1,
      [OP_SET_LOCAL_2] = &&DO_OP_SET_LOCAL_2,
      [OP_SET_LOCAL_3] = &&DO_OP_SET_LOCAL_3,
      [OP_GET_GLOBAL] = &&DO_OP_GET_GLOBAL,
      [OP_GET_GLOBAL_LONG] = &&DO_OP_GET_GLOBAL_LONG,
      [OP_DEFINE_GLOBAL] = &&DO_OP_DEFINE_GLOBAL,
      [OP_DEFINE_GLOBAL_LONG] = &&DO_OP_DEFINE_GLOBAL_LONG,
      [OP_SET_GLOBAL] = &&DO_OP_SET_GLOBAL,
      [OP_SET_GLOBAL_LONG] = &&DO_OP_SET_GLOBAL_LONG,
      [OP_GET_UPVALUE] = &&DO_OP_GET_UPVALUE,
      [OP_SET_UPVALUE] = &&DO_OP_SET_UPVALUE,
      [OP_GET_PROPERTY] = &&DO_OP_GET_PROPERTY,
      [OP_GET_PROPERTY_LONG] = &&DO_OP_GET_PROPERTY_LONG,
      [OP_SET_PROPERTY] = &&DO_OP_SET_PROPERTY,
      [OP_SET_PROPERTY_LONG] = &&DO_OP_SET_PROPERTY_LONG,
      [OP_GET_SUPER] = &&DO_OP_GET_SUPER,
      [OP_GET_SUPER_LONG] = &&DO_OP_GET_SUPER_LONG,
      [OP_EQUAL] = &&DO_OP_EQUAL,
      [OP_GREATER] = &&DO_OP_GREATER,
      [OP_LESS] = &&DO_OP_LESS,
      [OP_ADD] = &&DO_OP_ADD,
      [OP_SUBTRACT] = &&DO_OP_SUBTRACT,
      [OP_MULTIPLY] = &&DO_OP_MULTIPLY,
      [OP_DIVIDE] = &&DO_OP_DIVIDE,
      [OP_NOT] = &&DO_OP_NOT,
      [OP_NEGATE] = &&DO_OP_NEGATE,
      [OP_PRINT] = &&DO_OP_PRINT,
      [OP_JUMP] = &&DO_OP_JUMP,
      [OP_JUMP_IF_FALSE] = &&DO_OP_JUMP_IF_FALSE,
      [OP_LOOP] = &&DO_OP_LOOP,
      [OP_CALL] = &&DO_OP_CALL,
      [OP_INVOKE] = &&DO_OP_INVOKE,
      [OP_SUPER_INVOKE] = &&DO_OP_SUPER_INVOKE,
      [OP_CLOSURE] = &&DO_OP_CLOSURE,
      [OP_CLOSURE_LONG] = &&DO_OP_CLOSURE_LONG,
      [OP_CLOSE_UPVALUE] = &&DO_OP_CLOSE_UPVALUE,
      [OP_RETURN] = &&DO_OP_RETURN,
      [OP_CLASS] = &&DO_OP_CLASS,
      [OP_CLASS_LONG] = &&DO_OP_CLASS_LONG,
      [OP_INHERIT] = &&DO_OP_INHERIT,
      [OP_METHOD] = &&DO_OP_METHOD,
      [OP_METHOD_LONG] = &&DO_OP_METHOD_LONG,
      [OP_USE] = &&DO_OP_USE,
      [OP_USE_LONG] = &&DO_OP_USE_LONG,
      [OP_TRY] = &&DO_OP_TRY,
      [OP_CATCH] = &&DO_OP_CATCH,
      [OP_END_TRY] = &&DO_OP_END_TRY,
      [OP_THROW] = &&DO_OP_THROW,
      [OP_ACTOR_SEND] = &&DO_OP_ACTOR_SEND,
      [OP_ACTOR_REQUEST] = &&DO_OP_ACTOR_REQUEST,
      [OP_INTERFACE] = &&DO_OP_INTERFACE,
      [OP_INTERFACE_LONG] = &&DO_OP_INTERFACE_LONG,
      [OP_TRAIT] = &&DO_OP_TRAIT,
      [OP_TRAIT_LONG] = &&DO_OP_TRAIT_LONG,
      [OP_IMPLEMENT] = &&DO_OP_IMPLEMENT,
      [OP_INTENT] = &&DO_OP_INTENT,
      [OP_INTENT_LONG] = &&DO_OP_INTENT_LONG,
      [OP_RESOLVER] = &&DO_OP_RESOLVER,
      [OP_RESOLVER_LONG] = &&DO_OP_RESOLVER_LONG,
      [OP_MAKE_FOREIGN] = &&DO_OP_MAKE_FOREIGN,
      [OP_MODULO] = &&DO_OP_MODULO,
      [OP_POWER] = &&DO_OP_POWER,
      [OP_BIT_AND] = &&DO_OP_BIT_AND,
      [OP_BIT_OR] = &&DO_OP_BIT_OR,
      [OP_BIT_XOR] = &&DO_OP_BIT_XOR,
      [OP_BIT_NOT] = &&DO_OP_BIT_NOT,
      [OP_LEFT_SHIFT] = &&DO_OP_LEFT_SHIFT,
      [OP_RIGHT_SHIFT] = &&DO_OP_RIGHT_SHIFT,
      [OP_MAT_MUL] = &&DO_OP_MAT_MUL,
      [OP_MAKE_TENSOR] = &&DO_OP_MAKE_TENSOR,
      [OP_UNWRAP] = &&DO_OP_UNWRAP,
      [OP_CONTEXT] = &&DO_OP_CONTEXT,
      [OP_CONTEXT_LONG] = &&DO_OP_CONTEXT_LONG,
      [OP_LAYER] = &&DO_OP_LAYER,
      [OP_LAYER_LONG] = &&DO_OP_LAYER_LONG,
      [OP_ACTIVATE] = &&DO_OP_ACTIVATE,
      [OP_END_ACTIVATE] = &&DO_OP_END_ACTIVATE,
      [OP_LESS_EQUAL] = &&DO_OP_LESS_EQUAL,
      [OP_GREATER_EQUAL] = &&DO_OP_GREATER_EQUAL,
      [OP_NOT_EQUAL] = &&DO_OP_NOT_EQUAL,
      [OP_POP_JUMP_IF_FALSE] = &&DO_OP_POP_JUMP_IF_FALSE,
      [OP_JUMP_IF_NIL] = &&DO_OP_JUMP_IF_NIL,
      [OP_JUMP_IF_NOT_NIL] = &&DO_OP_JUMP_IF_NOT_NIL,
      [OP_CALL_SELF] = &&DO_OP_CALL_SELF,
      [OP_INC_LOCAL] = &&DO_OP_INC_LOCAL,
      [OP_DEC_LOCAL] = &&DO_OP_DEC_LOCAL,
      [OP_HALT] = &&DO_OP_HALT
  };
  #pragma GCC diagnostic pop

  if (pvm->metrics.profileMode) pvm->metrics.instructionsExecuted++;
  DISPATCH();
  #define CASE_OP(name) DO_##name:
#else
  #define DISPATCH() break
  #define CASE_OP(name) case name:
  for (;;) {
    if (pvm->metrics.profileMode) pvm->metrics.instructionsExecuted++;
    uint8_t instruction = READ_BYTE();
    switch (instruction) {
#endif

  CASE_OP(OP_CONSTANT) {
      PUSH(READ_CONSTANT());
      DISPATCH();
  }
  
  CASE_OP(OP_CONSTANT_LONG) {
      uint32_t index = ip[0] | (ip[1] << 8) | (ip[2] << 16);
      ip += 3;
      PUSH(frame->closure->function->chunk.constants.values[index]);
      DISPATCH();
  }
  
  CASE_OP(OP_NOP) {
      DISPATCH();
  }
  
  CASE_OP(OP_NIL) {
      PUSH(NULL_VAL);
      DISPATCH();
  }
  
  CASE_OP(OP_TRUE) {
      PUSH(BOOL_VAL(true));
      DISPATCH();
  }
  
  CASE_OP(OP_FALSE) {
      PUSH(BOOL_VAL(false));
      DISPATCH();
  }
  
  CASE_OP(OP_POP) {
      stackTop--;
      DISPATCH();
  }
  
  CASE_OP(OP_DUP) {
      PUSH(stackTop[-1]);
      DISPATCH();
  }
  
  CASE_OP(OP_BUILD_LIST) {
      int count = READ_BYTE();
      STORE_FRAME();         /* sync stackTop so GC sees live values during allocation */
      ObjList* list = newList();
      LOAD_FRAME();
      PUSH(OBJ_VAL(list)); 
      if (count > 0) {
          STORE_FRAME();
          list->items = ALLOCATE(pvm, Value, count);
          LOAD_FRAME();
          list->capacity = count;
          list->count = count;
          
          /* Safety check */
          if (stackTop - (count + 1) < pvm->stack) {
              STORE_FRAME();
              runtimeError(pvm, "Stack underflow building list. Count: %d, Stack depth: %d", 
                           count, (int)(stackTop - pvm->stack));
              return INTERPRET_RUNTIME_ERROR;
          }

          for (int i = count - 1; i >= 0; i--) {
              list->items[i] = stackTop[-2 - (count - 1 - i)];
          }
          Value listVal = stackTop[-1];
          stackTop -= (count + 1);
          PUSH(listVal);
      }
      DISPATCH();
  }
  
  CASE_OP(OP_BUILD_MAP) {
      int count = READ_BYTE();
      STORE_FRAME();          /* sync stackTop so GC is safe during dictionary allocation */
      ObjDictionary* dict = newDictionary();
      LOAD_FRAME();
      if ((size_t)(stackTop - pvm->stack) < (size_t)(count * 2)) {
          STORE_FRAME();
          runtimeError(pvm, "Stack underflow building dictionary.");
          return INTERPRET_RUNTIME_ERROR;
      }
      PUSH(OBJ_VAL(dict)); 
      for (int i = 0; i < count; i++) {
          Value val = stackTop[-2];
          Value key = stackTop[-3];
          if (!IS_STRING(key)) {
              STORE_FRAME();
              runtimeError(pvm, "Dictionary key must be a string.");
              return INTERPRET_RUNTIME_ERROR;
          }
          STORE_FRAME();
          tableSet(&dict->items, AS_STRING(key), val);
          Value dictVal = stackTop[-1];
          stackTop -= 3;
          PUSH(dictVal);
      }
      DISPATCH();
  }
  
  CASE_OP(OP_GET_INDEX) {
      Value targetVal = stackTop[-2];
      Value indexVal = stackTop[-1];
      if (IS_LIST(targetVal)) {
          int index = 0;
          if (!IS_NUMBER(indexVal) || !doubleToIntChecked(AS_NUMBER(indexVal), &index)) {
              STORE_FRAME();
              runtimeError(pvm, "List index must be a finite integer number.");
              return INTERPRET_RUNTIME_ERROR;
          }
          ObjList* list = AS_LIST(targetVal);
          if (index < 0 || index >= list->count) {
              STORE_FRAME();
              runtimeError(pvm, "List index out of bounds.");
              return INTERPRET_RUNTIME_ERROR;
          }
          stackTop -= 2;
          PUSH(list->items[index]);
      } else if (IS_DICTIONARY(targetVal)) {
          if (!IS_STRING(indexVal)) {
              STORE_FRAME();
              runtimeError(pvm, "Dictionary key must be a string.");
              return INTERPRET_RUNTIME_ERROR;
          }
          ObjDictionary* dict = AS_DICTIONARY(targetVal);
          Value val;
          stackTop -= 2;
          if (tableGet(&dict->items, AS_STRING(indexVal), &val)) {
              PUSH(val);
          } else {
              PUSH(NULL_VAL); 
          }
      } else if (IS_TENSOR(targetVal)) {
          int index = 0;
          if (!IS_NUMBER(indexVal) || !doubleToIntChecked(AS_NUMBER(indexVal), &index)) {
              STORE_FRAME();
              runtimeError(pvm, "Tensor index must be a finite integer number.");
              return INTERPRET_RUNTIME_ERROR;
          }
          ObjTensor* t = AS_TENSOR(targetVal);
          if (t->dimCount <= 0 || t->dims == NULL || index < 0 || index >= t->dims[0]) {
              STORE_FRAME();
              runtimeError(pvm, "Tensor index out of bounds.");
              return INTERPRET_RUNTIME_ERROR;
          }
          if (t->dimCount == 1) {
              stackTop -= 2;
              PUSH(NUMBER_VAL(t->data[index]));
          } else {
              int newDimCount = t->dimCount - 1;
              int* newDims = &t->dims[1];
              int subSize = 1;
              for (int i = 0; i < newDimCount; i++) subSize *= newDims[i];
              double* newData = &t->data[index * subSize];
              STORE_FRAME();
              ObjTensor* subTensor = newTensor(newDimCount, newDims, newData);
              LOAD_FRAME();
              stackTop -= 2;
              PUSH(OBJ_VAL(subTensor));
          }
      } else if (IS_STRING(targetVal)) {
          int index = 0;
          if (!IS_NUMBER(indexVal) || !doubleToIntChecked(AS_NUMBER(indexVal), &index)) {
              STORE_FRAME();
              runtimeError(pvm, "String index must be a finite integer number.");
              return INTERPRET_RUNTIME_ERROR;
          }
          ObjString* str = AS_STRING(targetVal);
          if (index < 0 || index >= str->length) {
              STORE_FRAME();
              runtimeError(pvm, "String index out of bounds.");
              return INTERPRET_RUNTIME_ERROR;
          }
          char c = str->chars[index];
          STORE_FRAME();
          Value ch = OBJ_VAL(copyString(&c, 1));
          LOAD_FRAME();
          stackTop -= 2;
          PUSH(ch);
      } else if (IS_INSTANCE(targetVal)) {
          STORE_FRAME();
          if (checkInstanceOperator(pvm, targetVal, "operator[]")) {
              ObjString* opStr = copyString("operator[]", 10);
              if (!invoke(opStr, 1, pvm)) {
                  return INTERPRET_RUNTIME_ERROR;
              }
              LOAD_FRAME();
          } else {
              runtimeError(pvm, "Can only index lists and dictionaries.");
              return INTERPRET_RUNTIME_ERROR;
          }
      } else {
          STORE_FRAME();
          runtimeError(pvm, "Can only index lists and dictionaries.");
          return INTERPRET_RUNTIME_ERROR;
      }
      DISPATCH();
  }
  
  CASE_OP(OP_SET_INDEX) {
      Value value = stackTop[-1];
      Value indexVal = stackTop[-2];
      Value targetVal = stackTop[-3];
      if (IS_LIST(targetVal)) {
          int index = 0;
          if (!IS_NUMBER(indexVal) || !doubleToIntChecked(AS_NUMBER(indexVal), &index)) {
              STORE_FRAME();
              runtimeError(pvm, "List index must be a finite integer number.");
              return INTERPRET_RUNTIME_ERROR;
          }
          ObjList* list = AS_LIST(targetVal);
          if (index < 0 || index >= list->count) {
              STORE_FRAME();
              runtimeError(pvm, "List index out of bounds.");
              return INTERPRET_RUNTIME_ERROR;
          }
          list->items[index] = value;
          stackTop -= 3;
          PUSH(value);
      } else if (IS_DICTIONARY(targetVal)) {
          if (!IS_STRING(indexVal)) {
              STORE_FRAME();
              runtimeError(pvm, "Dictionary key must be a string.");
              return INTERPRET_RUNTIME_ERROR;
          }
          ObjDictionary* dict = AS_DICTIONARY(targetVal);
          STORE_FRAME();
          tableSet(&dict->items, AS_STRING(indexVal), value);
          stackTop -= 3;
          PUSH(value);
      } else if (IS_INSTANCE(targetVal)) {
          STORE_FRAME();
          if (checkInstanceOperator(pvm, targetVal, "operator[]=")) {
              ObjString* opStr = copyString("operator[]=", 11);
              if (!invoke(opStr, 2, pvm)) {
                  return INTERPRET_RUNTIME_ERROR;
              }
              LOAD_FRAME();
          } else {
              runtimeError(pvm, "Can only index lists and dictionaries.");
              return INTERPRET_RUNTIME_ERROR;
          }
      } else {
          STORE_FRAME();
          runtimeError(pvm, "Can only index lists and dictionaries.");
          return INTERPRET_RUNTIME_ERROR;
      }
      DISPATCH();
  }
  
  CASE_OP(OP_GET_LOCAL) {
      uint8_t slot = READ_BYTE();
      PUSH(frame->slots[slot]);
      DISPATCH();
  }

  CASE_OP(OP_GET_LOCAL_0) { PUSH(frame->slots[0]); DISPATCH(); }
  CASE_OP(OP_GET_LOCAL_1) { PUSH(frame->slots[1]); DISPATCH(); }
  CASE_OP(OP_GET_LOCAL_2) { PUSH(frame->slots[2]); DISPATCH(); }
  CASE_OP(OP_GET_LOCAL_3) { PUSH(frame->slots[3]); DISPATCH(); }

  CASE_OP(OP_SET_LOCAL) {
      uint8_t slot = READ_BYTE();
      frame->slots[slot] = stackTop[-1];
      DISPATCH();
  }

  CASE_OP(OP_SET_LOCAL_0) { frame->slots[0] = stackTop[-1]; DISPATCH(); }
  CASE_OP(OP_SET_LOCAL_1) { frame->slots[1] = stackTop[-1]; DISPATCH(); }
  CASE_OP(OP_SET_LOCAL_2) { frame->slots[2] = stackTop[-1]; DISPATCH(); }
  CASE_OP(OP_SET_LOCAL_3) { frame->slots[3] = stackTop[-1]; DISPATCH(); }

  CASE_OP(OP_INC_LOCAL) {
      uint8_t slot = READ_BYTE();
      if (!IS_NUMBER(frame->slots[slot])) {
          STORE_FRAME();
          runtimeError(pvm, "Operand must be a number.");
          return INTERPRET_RUNTIME_ERROR;
      }
      frame->slots[slot] = NUMBER_VAL(AS_NUMBER(frame->slots[slot]) + 1.0);
      PUSH(frame->slots[slot]);
      DISPATCH();
  }

  CASE_OP(OP_DEC_LOCAL) {
      uint8_t slot = READ_BYTE();
      if (!IS_NUMBER(frame->slots[slot])) {
          STORE_FRAME();
          runtimeError(pvm, "Operand must be a number.");
          return INTERPRET_RUNTIME_ERROR;
      }
      frame->slots[slot] = NUMBER_VAL(AS_NUMBER(frame->slots[slot]) - 1.0);
      PUSH(frame->slots[slot]);
      DISPATCH();
  }

  
  CASE_OP(OP_GET_GLOBAL) {
      ObjString* name = READ_STRING();
      ObjFunction* func = frame->closure->function;

      if (pvm->activeContextCount > 0) {
          Value value;
          STORE_FRAME();
          if (resolveContextualMethod(pvm, name, &value)) {
              PUSH(value);
              DISPATCH();
          }
      }

      /* GIC FAST PATH: If we have a valid entry cached for this table state, use it. */
      if (func->cache != NULL && pvm->globals.entries != NULL) {
          GICEntry* cache = &((GICEntry*)func->cache)[(size_t)(ip - 1 - func->chunk.code)];
          if (cache->entries == pvm->globals.entries && cache->entry != NULL && cache->entry->key == name) {
              PUSH(cache->entry->value);
              DISPATCH();
          }
      }

      // tableGet SLOW PATH
      Entry* entry = tableGetEntry(&pvm->globals, name);
      if (entry == NULL) {
        STORE_FRAME();
        runtimeError(pvm, "Undefined variable '%s'.", name->chars);
        return INTERPRET_RUNTIME_ERROR;
      }
      
      /* Populate/Update Cache */
      if (func->cache == NULL) {
          STORE_FRAME();
          size_t cacheSize = sizeof(GICEntry) * (size_t)func->chunk.count;
          func->cache = reallocate(pvm, NULL, 0, cacheSize);
          memset(func->cache, 0, cacheSize);
          LOAD_FRAME();
      }
      GICEntry* cache = &((GICEntry*)func->cache)[(size_t)(ip - 1 - func->chunk.code)];
      cache->entries = pvm->globals.entries;
      cache->entry = entry;

      PUSH(entry->value);
      DISPATCH();
  }
  

  CASE_OP(OP_GET_GLOBAL_LONG) {
      const uint8_t* opIp = ip - 1; /* opcode address, for GIC cache index */
      uint32_t nameIndex = ip[0] | (ip[1] << 8) | (ip[2] << 16);
      ip += 3;
      ObjString* name = AS_STRING(frame->closure->function->chunk.constants.values[nameIndex]);
      ObjFunction* func = frame->closure->function;

      if (pvm->activeContextCount > 0) {
          Value value;
          STORE_FRAME();
          if (resolveContextualMethod(pvm, name, &value)) {
              PUSH(value);
              DISPATCH();
          }
      }

      /* GIC FAST PATH: If we have a valid entry cached for this table state, use it. */
      if (func->cache != NULL && pvm->globals.entries != NULL) {
          GICEntry* cache = &((GICEntry*)func->cache)[(size_t)(opIp - func->chunk.code)];
          if (cache->entries == pvm->globals.entries && cache->entry != NULL && cache->entry->key == name) {
              PUSH(cache->entry->value);
              DISPATCH();
          }
      }

      // tableGet SLOW PATH
      Entry* entry = tableGetEntry(&pvm->globals, name);
      if (entry == NULL) {
        STORE_FRAME();
        runtimeError(pvm, "Undefined variable '%s'.", name->chars);
        return INTERPRET_RUNTIME_ERROR;
      }
      
      /* Populate/Update Cache */
      if (func->cache == NULL) {
          STORE_FRAME();
          size_t cacheSize = sizeof(GICEntry) * (size_t)func->chunk.count;
          func->cache = reallocate(pvm, NULL, 0, cacheSize);
          memset(func->cache, 0, cacheSize);
          LOAD_FRAME();
      }
      GICEntry* cache = &((GICEntry*)func->cache)[(size_t)(opIp - func->chunk.code)];
      cache->entries = pvm->globals.entries;
      cache->entry = entry;

      PUSH(entry->value);
      DISPATCH();
  }
  CASE_OP(OP_DEFINE_GLOBAL) {
      ObjString* name = READ_STRING();
      STORE_FRAME();
      tableSet(&pvm->globals, name, stackTop[-1]);
      stackTop--;
      DISPATCH();
  }
  

  CASE_OP(OP_DEFINE_GLOBAL_LONG) {
      uint32_t nameIndex = ip[0] | (ip[1] << 8) | (ip[2] << 16);
      ip += 3;
      ObjString* name = AS_STRING(frame->closure->function->chunk.constants.values[nameIndex]);
      STORE_FRAME();
      tableSet(&pvm->globals, name, stackTop[-1]);
      stackTop--;
      DISPATCH();
  }
  CASE_OP(OP_SET_GLOBAL) {
      ObjString* name = READ_STRING();
      STORE_FRAME();
      if (tableSet(&pvm->globals, name, stackTop[-1])) {
        tableDelete(&pvm->globals, name);
        runtimeError(pvm, "Undefined variable '%s'.", name->chars);
        return INTERPRET_RUNTIME_ERROR;
      }
      DISPATCH();
  }
  

  CASE_OP(OP_SET_GLOBAL_LONG) {
      uint32_t nameIndex = ip[0] | (ip[1] << 8) | (ip[2] << 16);
      ip += 3;
      ObjString* name = AS_STRING(frame->closure->function->chunk.constants.values[nameIndex]);
      STORE_FRAME();
      if (tableSet(&pvm->globals, name, stackTop[-1])) {
        tableDelete(&pvm->globals, name);
        runtimeError(pvm, "Undefined variable '%s'.", name->chars);
        return INTERPRET_RUNTIME_ERROR;
      }
      DISPATCH();
  }
  CASE_OP(OP_GET_UPVALUE) {
      uint8_t slot = READ_BYTE();
      PUSH(*frame->closure->upvalues[slot]->location);
      DISPATCH();
  }
  
  CASE_OP(OP_SET_UPVALUE) {
      uint8_t slot = READ_BYTE();
      *frame->closure->upvalues[slot]->location = stackTop[-1];
      DISPATCH();
  }
  
  CASE_OP(OP_GET_PROPERTY) {
      ObjString* name = READ_STRING();
      Value target = stackTop[-1];
      if (IS_INSTANCE(target)) {
          ObjInstance* instance = AS_INSTANCE(target);
          Value value;
          if (tableGet(&instance->fields, name, &value)) {
              stackTop[-1] = value;
              DISPATCH();
          }
          STORE_FRAME();
          if (!bindMethod(instance->klass, name, pvm)) {
              return INTERPRET_RUNTIME_ERROR;
          }
          LOAD_FRAME();
      } else if (IS_MODULE(target)) {
          ObjModule* module = AS_MODULE(target);
          Value value;
          if (tableGet(&module->exports, name, &value)) {
              stackTop[-1] = value;
              DISPATCH();
          }
          STORE_FRAME();
          runtimeError(pvm, "Undefined property '%s' in module '%s'.", name->chars, module->name->chars);
          return INTERPRET_RUNTIME_ERROR;
      } else if (IS_CLASS(target)) {
          ObjClass* klass = AS_CLASS(target);
          Value value;
          if (tableGet(&klass->methods, name, &value)) {
              stackTop[-1] = value;
              DISPATCH();
          }
          STORE_FRAME();
          runtimeError(pvm, "Undefined static property '%s' in class '%s'.", name->chars, klass->name->chars);
          return INTERPRET_RUNTIME_ERROR;
      } else if (IS_DICTIONARY(target)) {
          // Dictionary dot access mirrors subscript semantics:
          // d.key reads d["key"]; missing keys yield null.
          ObjDictionary* dict = AS_DICTIONARY(target);
          Value value;
          stackTop[-1] = tableGet(&dict->items, name, &value) ? value : NIL_VAL;
      } else {
          STORE_FRAME();
          runtimeError(pvm, "Only instances and modules have properties.");
          return INTERPRET_RUNTIME_ERROR;
      }
      DISPATCH();
  }
  

  CASE_OP(OP_GET_PROPERTY_LONG) {
      uint32_t nameIndex = ip[0] | (ip[1] << 8) | (ip[2] << 16);
      ip += 3;
      ObjString* name = AS_STRING(frame->closure->function->chunk.constants.values[nameIndex]);
      Value target = stackTop[-1];
      if (IS_INSTANCE(target)) {
          ObjInstance* instance = AS_INSTANCE(target);
          Value value;
          if (tableGet(&instance->fields, name, &value)) {
              stackTop[-1] = value;
              DISPATCH();
          }
          STORE_FRAME();
          if (!bindMethod(instance->klass, name, pvm)) {
              return INTERPRET_RUNTIME_ERROR;
          }
          LOAD_FRAME();
      } else if (IS_MODULE(target)) {
          ObjModule* module = AS_MODULE(target);
          Value value;
          if (tableGet(&module->exports, name, &value)) {
              stackTop[-1] = value;
              DISPATCH();
          }
          STORE_FRAME();
          runtimeError(pvm, "Undefined property '%s' in module '%s'.", name->chars, module->name->chars);
          return INTERPRET_RUNTIME_ERROR;
      } else if (IS_CLASS(target)) {
          ObjClass* klass = AS_CLASS(target);
          Value value;
          if (tableGet(&klass->methods, name, &value)) {
              stackTop[-1] = value;
              DISPATCH();
          }
          STORE_FRAME();
          runtimeError(pvm, "Undefined static property '%s' in class '%s'.", name->chars, klass->name->chars);
          return INTERPRET_RUNTIME_ERROR;
      } else if (IS_DICTIONARY(target)) {
          // Dictionary dot access mirrors subscript semantics:
          // d.key reads d["key"]; missing keys yield null.
          ObjDictionary* dict = AS_DICTIONARY(target);
          Value value;
          stackTop[-1] = tableGet(&dict->items, name, &value) ? value : NIL_VAL;
      } else {
          STORE_FRAME();
          runtimeError(pvm, "Only instances and modules have properties.");
          return INTERPRET_RUNTIME_ERROR;
      }
      DISPATCH();
  }
  CASE_OP(OP_SET_PROPERTY) {
      ObjString* name = READ_STRING();
      if (IS_INSTANCE(stackTop[-2])) {
          ObjInstance* instance = AS_INSTANCE(stackTop[-2]);
          STORE_FRAME();
          tableSet(&instance->fields, name, stackTop[-1]);
          Value value = stackTop[-1];
          stackTop -= 2;
          PUSH(value);
      } else if (IS_CLASS(stackTop[-2])) {
          ObjClass* klass = AS_CLASS(stackTop[-2]);
          STORE_FRAME();
          tableSet(&klass->methods, name, stackTop[-1]);
          Value value = stackTop[-1];
          stackTop -= 2;
          PUSH(value);
      } else if (IS_DICTIONARY(stackTop[-2])) {
          ObjDictionary* dict = AS_DICTIONARY(stackTop[-2]);
          STORE_FRAME();
          tableSet(&dict->items, name, stackTop[-1]);
          Value value = stackTop[-1];
          stackTop -= 2;
          PUSH(value);
      } else {
        STORE_FRAME();
        runtimeError(pvm, "Only instances and classes have fields.");
        return INTERPRET_RUNTIME_ERROR;
      }
      DISPATCH();
  }
  

  CASE_OP(OP_SET_PROPERTY_LONG) {
      uint32_t nameIndex = ip[0] | (ip[1] << 8) | (ip[2] << 16);
      ip += 3;
      ObjString* name = AS_STRING(frame->closure->function->chunk.constants.values[nameIndex]);
      if (IS_INSTANCE(stackTop[-2])) {
          ObjInstance* instance = AS_INSTANCE(stackTop[-2]);
          STORE_FRAME();
          tableSet(&instance->fields, name, stackTop[-1]);
          Value value = stackTop[-1];
          stackTop -= 2;
          PUSH(value);
      } else if (IS_CLASS(stackTop[-2])) {
          ObjClass* klass = AS_CLASS(stackTop[-2]);
          STORE_FRAME();
          tableSet(&klass->methods, name, stackTop[-1]);
          Value value = stackTop[-1];
          stackTop -= 2;
          PUSH(value);
      } else if (IS_DICTIONARY(stackTop[-2])) {
          ObjDictionary* dict = AS_DICTIONARY(stackTop[-2]);
          STORE_FRAME();
          tableSet(&dict->items, name, stackTop[-1]);
          Value value = stackTop[-1];
          stackTop -= 2;
          PUSH(value);
      } else {
        STORE_FRAME();
        runtimeError(pvm, "Only instances and classes have fields.");
        return INTERPRET_RUNTIME_ERROR;
      }
      DISPATCH();
  }
  CASE_OP(OP_GET_SUPER) {
      ObjString* name = READ_STRING();
      if (!IS_CLASS(stackTop[-1])) {
          STORE_FRAME();
          runtimeError(pvm, "Superclass must be a class.");
          return INTERPRET_RUNTIME_ERROR;
      }
      ObjClass* superclass = AS_CLASS(*(--stackTop));
      STORE_FRAME();
      if (!bindMethod(superclass, name, pvm)) {
        return INTERPRET_RUNTIME_ERROR;
      }
      LOAD_FRAME();
      DISPATCH();
  }
  

  CASE_OP(OP_GET_SUPER_LONG) {
      uint32_t nameIndex = ip[0] | (ip[1] << 8) | (ip[2] << 16);
      ip += 3;
      ObjString* name = AS_STRING(frame->closure->function->chunk.constants.values[nameIndex]);
      if (!IS_CLASS(stackTop[-1])) {
          STORE_FRAME();
          runtimeError(pvm, "Superclass must be a class.");
          return INTERPRET_RUNTIME_ERROR;
      }
      ObjClass* superclass = AS_CLASS(*(--stackTop));
      STORE_FRAME();
      if (!bindMethod(superclass, name, pvm)) {
        return INTERPRET_RUNTIME_ERROR;
      }
      LOAD_FRAME();
      DISPATCH();
  }
  CASE_OP(OP_EQUAL) {
      Value b = stackTop[-1];
      Value a = stackTop[-2];
      if (IS_NUMBER(a) && IS_NUMBER(b)) {
          stackTop -= 2;
          PUSH(BOOL_VAL(AS_NUMBER(a) == AS_NUMBER(b)));
      } else if (IS_INSTANCE(a)) {
          STORE_FRAME();
          if (checkInstanceOperator(pvm, a, "operator==")) {
              ObjString* opStr = copyString("operator==", 10);
              if (!invoke(opStr, 1, pvm)) {
                  return INTERPRET_RUNTIME_ERROR;
              }
              LOAD_FRAME();
          } else {
              stackTop -= 2;
              PUSH(BOOL_VAL(a == b));
          }
      } else {
          stackTop -= 2;
          if (IS_STRING(a) && IS_STRING(b)) {
              ObjString* s1 = AS_STRING(a);
              ObjString* s2 = AS_STRING(b);
              PUSH(BOOL_VAL(s1 == s2 || (s1->length == s2->length && memcmp(s1->chars, s2->chars, s1->length) == 0)));
          } else {
              PUSH(BOOL_VAL(a == b));
          }
      }
      DISPATCH();
  }

  CASE_OP(OP_NOT_EQUAL) {
      Value b = stackTop[-1];
      Value a = stackTop[-2];
      if (IS_NUMBER(a) && IS_NUMBER(b)) {
          stackTop -= 2;
          PUSH(BOOL_VAL(AS_NUMBER(a) != AS_NUMBER(b)));
      } else if (IS_INSTANCE(a)) {
          STORE_FRAME();
          if (checkInstanceOperator(pvm, a, "operator!=")) {
              ObjString* opStr = copyString("operator!=", 10);
              if (!invoke(opStr, 1, pvm)) {
                  return INTERPRET_RUNTIME_ERROR;
              }
              LOAD_FRAME();
          } else {
              stackTop -= 2;
              PUSH(BOOL_VAL(a != b));
          }
      } else {
          stackTop -= 2;
          if (IS_STRING(a) && IS_STRING(b)) {
              ObjString* s1 = AS_STRING(a);
              ObjString* s2 = AS_STRING(b);
              PUSH(BOOL_VAL(!(s1 == s2 || (s1->length == s2->length && memcmp(s1->chars, s2->chars, s1->length) == 0))));
          } else {
              PUSH(BOOL_VAL(a != b));
          }
      }
      DISPATCH();
  }
  
  CASE_OP(OP_GREATER) {
      Value b = stackTop[-1];
      Value a = stackTop[-2];
      if (IS_NUMBER(a) && IS_NUMBER(b)) {
          stackTop -= 2;
          PUSH(BOOL_VAL(AS_NUMBER(a) > AS_NUMBER(b)));
      } else if (IS_INSTANCE(a)) {
          STORE_FRAME();
          if (checkInstanceOperator(pvm, a, "operator>")) {
              ObjString* opStr = copyString("operator>", 9);
              if (!invoke(opStr, 1, pvm)) {
                  return INTERPRET_RUNTIME_ERROR;
              }
              LOAD_FRAME();
          } else {
              runtimeError(pvm, "Operands must be numbers.");
              return INTERPRET_RUNTIME_ERROR;
          }
      } else {
          STORE_FRAME();
          runtimeError(pvm, "Operands must be numbers.");
          return INTERPRET_RUNTIME_ERROR;
      }
      DISPATCH();
  }

  CASE_OP(OP_GREATER_EQUAL) {
      Value b = stackTop[-1];
      Value a = stackTop[-2];
      if (IS_NUMBER(a) && IS_NUMBER(b)) {
          stackTop -= 2;
          PUSH(BOOL_VAL(AS_NUMBER(a) >= AS_NUMBER(b)));
      } else if (IS_INSTANCE(a)) {
          STORE_FRAME();
          if (checkInstanceOperator(pvm, a, "operator>=")) {
              ObjString* opStr = copyString("operator>=", 10);
              if (!invoke(opStr, 1, pvm)) {
                  return INTERPRET_RUNTIME_ERROR;
              }
              LOAD_FRAME();
          } else {
              runtimeError(pvm, "Operands must be numbers.");
              return INTERPRET_RUNTIME_ERROR;
          }
      } else {
          STORE_FRAME();
          runtimeError(pvm, "Operands must be numbers.");
          return INTERPRET_RUNTIME_ERROR;
      }
      DISPATCH();
  }
  
  CASE_OP(OP_LESS) {
      Value b = stackTop[-1];
      Value a = stackTop[-2];
      if (IS_NUMBER(a) && IS_NUMBER(b)) {
          stackTop -= 2;
          PUSH(BOOL_VAL(AS_NUMBER(a) < AS_NUMBER(b)));
      } else if (IS_INSTANCE(a)) {
          STORE_FRAME();
          if (checkInstanceOperator(pvm, a, "operator<")) {
              ObjString* opStr = copyString("operator<", 9);
              if (!invoke(opStr, 1, pvm)) {
                  return INTERPRET_RUNTIME_ERROR;
              }
              LOAD_FRAME();
          } else {
              runtimeError(pvm, "Operands must be numbers.");
              return INTERPRET_RUNTIME_ERROR;
          }
      } else {
          STORE_FRAME();
          runtimeError(pvm, "Operands must be numbers.");
          return INTERPRET_RUNTIME_ERROR;
      }
      DISPATCH();
  }

  CASE_OP(OP_LESS_EQUAL) {
      Value b = stackTop[-1];
      Value a = stackTop[-2];
      if (IS_NUMBER(a) && IS_NUMBER(b)) {
          stackTop -= 2;
          PUSH(BOOL_VAL(AS_NUMBER(a) <= AS_NUMBER(b)));
      } else if (IS_INSTANCE(a)) {
          STORE_FRAME();
          if (checkInstanceOperator(pvm, a, "operator<=")) {
              ObjString* opStr = copyString("operator<=", 10);
              if (!invoke(opStr, 1, pvm)) {
                  return INTERPRET_RUNTIME_ERROR;
              }
              LOAD_FRAME();
          } else {
              runtimeError(pvm, "Operands must be numbers.");
              return INTERPRET_RUNTIME_ERROR;
          }
      } else {
          STORE_FRAME();
          runtimeError(pvm, "Operands must be numbers.");
          return INTERPRET_RUNTIME_ERROR;
      }
      DISPATCH();
  }
  
  CASE_OP(OP_ADD) {
      if (IS_NUMBER(stackTop[-1]) && IS_NUMBER(stackTop[-2])) {
          double b = AS_NUMBER(*(--stackTop));
          double a = AS_NUMBER(*(--stackTop));
          PUSH(NUMBER_VAL(a + b));
      } else if (IS_INSTANCE(stackTop[-2])) {
          STORE_FRAME();
          if (checkInstanceOperator(pvm, stackTop[-2], "operator+")) {
              ObjString* opStr = copyString("operator+", 9);
              if (!invoke(opStr, 1, pvm)) {
                  return INTERPRET_RUNTIME_ERROR;
              }
              LOAD_FRAME();
          } else if (IS_STRING(stackTop[-1])) {
              stackTop[-2] = valueToObjString(stackTop[-2]);
              concatenate(pvm);
              LOAD_FRAME();
          } else {
              runtimeError(pvm, "Operands must be numbers or strings.");
              return INTERPRET_RUNTIME_ERROR;
          }
      } else if (IS_TENSOR(stackTop[-1]) || IS_TENSOR(stackTop[-2])) {
          STORE_FRAME();
          if (performTensorArithmetic(pvm, '+')) { LOAD_FRAME(); DISPATCH(); }
      } else if (IS_STRING(stackTop[-2]) || IS_STRING(stackTop[-1])) {
          STORE_FRAME();
          stackTop[-2] = valueToObjString(stackTop[-2]);
          stackTop[-1] = valueToObjString(stackTop[-1]);
          concatenate(pvm);
          LOAD_FRAME();
      } else {
          STORE_FRAME();
          runtimeError(pvm, "Operands must be numbers or strings.");
          return INTERPRET_RUNTIME_ERROR;
      }
      DISPATCH();
  }
  
  CASE_OP(OP_SUBTRACT) {
      if (IS_NUMBER(stackTop[-1]) && IS_NUMBER(stackTop[-2])) {
          double b = AS_NUMBER(*(--stackTop));
          double a = AS_NUMBER(*(--stackTop));
          PUSH(NUMBER_VAL(a - b));
      } else if (IS_INSTANCE(stackTop[-2])) {
          STORE_FRAME();
          if (checkInstanceOperator(pvm, stackTop[-2], "operator-")) {
              ObjString* opStr = copyString("operator-", 9);
              if (!invoke(opStr, 1, pvm)) {
                  return INTERPRET_RUNTIME_ERROR;
              }
              LOAD_FRAME();
          } else {
              runtimeError(pvm, "Operands must be numbers.");
              return INTERPRET_RUNTIME_ERROR;
          }
      } else {
          STORE_FRAME();
          if (performTensorArithmetic(pvm, '-')) { LOAD_FRAME(); DISPATCH(); }
          runtimeError(pvm, "Operands must be numbers.");
          return INTERPRET_RUNTIME_ERROR;
      }
      DISPATCH();
  }
  
  CASE_OP(OP_MULTIPLY) {
      if (IS_NUMBER(stackTop[-1]) && IS_NUMBER(stackTop[-2])) {
          double b = AS_NUMBER(*(--stackTop));
          double a = AS_NUMBER(*(--stackTop));
          PUSH(NUMBER_VAL(a * b));
      } else if (IS_INSTANCE(stackTop[-2])) {
          STORE_FRAME();
          if (checkInstanceOperator(pvm, stackTop[-2], "operator*")) {
              ObjString* opStr = copyString("operator*", 9);
              if (!invoke(opStr, 1, pvm)) {
                  return INTERPRET_RUNTIME_ERROR;
              }
              LOAD_FRAME();
          } else {
              runtimeError(pvm, "Operands must be numbers.");
              return INTERPRET_RUNTIME_ERROR;
          }
      } else {
          STORE_FRAME();
          if (performTensorArithmetic(pvm, '*')) { LOAD_FRAME(); DISPATCH(); }
          runtimeError(pvm, "Operands must be numbers.");
          return INTERPRET_RUNTIME_ERROR;
      }
      DISPATCH();
  }
  
  CASE_OP(OP_DIVIDE) {
      if (IS_NUMBER(stackTop[-1]) && IS_NUMBER(stackTop[-2])) {
          double b = AS_NUMBER(*(--stackTop));
          if (b == 0) {
              STORE_FRAME();
              runtimeError(pvm, "Division by zero.");
              return INTERPRET_RUNTIME_ERROR;
          }
          double a = AS_NUMBER(*(--stackTop));
          PUSH(NUMBER_VAL(a / b));
      } else if (IS_INSTANCE(stackTop[-2])) {
          STORE_FRAME();
          if (checkInstanceOperator(pvm, stackTop[-2], "operator/")) {
              ObjString* opStr = copyString("operator/", 9);
              if (!invoke(opStr, 1, pvm)) {
                  return INTERPRET_RUNTIME_ERROR;
              }
              LOAD_FRAME();
          } else {
              runtimeError(pvm, "Operands must be numbers.");
              return INTERPRET_RUNTIME_ERROR;
          }
      } else {
          STORE_FRAME();
          if (performTensorArithmetic(pvm, '/')) { LOAD_FRAME(); DISPATCH(); }
          runtimeError(pvm, "Operands must be numbers.");
          return INTERPRET_RUNTIME_ERROR;
      }
      DISPATCH();
  }
  
  CASE_OP(OP_NOT) {
      if (IS_INSTANCE(stackTop[-1])) {
          STORE_FRAME();
          if (checkInstanceOperator(pvm, stackTop[-1], "operator!")) {
              ObjString* opStr = copyString("operator!", 9);
              if (!invoke(opStr, 0, pvm)) {
                  return INTERPRET_RUNTIME_ERROR;
              }
              LOAD_FRAME();
          } else {
              Value val = *(--stackTop);
              PUSH(BOOL_VAL(isFalsey(val)));
          }
      } else {
          Value val = *(--stackTop);
          PUSH(BOOL_VAL(isFalsey(val)));
      }
      DISPATCH();
  }
  
  CASE_OP(OP_NEGATE) {
      if (IS_NUMBER(stackTop[-1])) {
          stackTop[-1] = NUMBER_VAL(-AS_NUMBER(stackTop[-1]));
      } else if (IS_INSTANCE(stackTop[-1])) {
          STORE_FRAME();
          if (checkInstanceOperator(pvm, stackTop[-1], "operator-unary")) {
              ObjString* opStr = copyString("operator-unary", 14);
              if (!invoke(opStr, 0, pvm)) {
                  return INTERPRET_RUNTIME_ERROR;
              }
              LOAD_FRAME();
          } else if (checkInstanceOperator(pvm, stackTop[-1], "operator-")) {
              ObjString* opStr = copyString("operator-", 9);
              if (!invoke(opStr, 0, pvm)) {
                  return INTERPRET_RUNTIME_ERROR;
              }
              LOAD_FRAME();
          } else {
              runtimeError(pvm, "Operand must be a number or implement operator-.");
              return INTERPRET_RUNTIME_ERROR;
          }
      } else {
          STORE_FRAME();
          runtimeError(pvm, "Operand must be a number.");
          return INTERPRET_RUNTIME_ERROR;
      }
      DISPATCH();
  }
  
  CASE_OP(OP_PRINT) {
      Value val = *(--stackTop);
      STORE_FRAME();
      printValue(val);
      printf("\n");
      fflush(stdout);
      DISPATCH();
  }
  
  CASE_OP(OP_JUMP) {
      uint16_t offset = READ_SHORT();
      ip += offset;
      DISPATCH();
  }
  
  CASE_OP(OP_JUMP_IF_FALSE) {
      uint16_t offset = READ_SHORT();
      if (isFalsey(stackTop[-1])) ip += offset;
      DISPATCH();
  }

  CASE_OP(OP_POP_JUMP_IF_FALSE) {
      uint16_t offset = READ_SHORT();
      Value cond = *(--stackTop);
      if (isFalsey(cond)) ip += offset;
      DISPATCH();
  }

  CASE_OP(OP_JUMP_IF_NIL) {
      uint16_t offset = READ_SHORT();
      Value value = *(--stackTop);
      if (IS_NIL(value)) ip += offset;
      DISPATCH();
  }

  CASE_OP(OP_JUMP_IF_NOT_NIL) {
      uint16_t offset = READ_SHORT();
      Value value = *(--stackTop);
      if (!IS_NIL(value)) ip += offset;
      DISPATCH();
  }
  
  CASE_OP(OP_LOOP) {
      uint16_t offset = READ_SHORT();
      ip -= offset;
      DISPATCH();
  }

  CASE_OP(OP_CALL_SELF) {
      int argCount = READ_BYTE();
      ObjClosure* closure = frame->closure;
      if (argCount != closure->function->arity) {
          STORE_FRAME();
          runtimeError(pvm, "Expected %d arguments but got %d.", closure->function->arity, argCount);
          return INTERPRET_RUNTIME_ERROR;
      }
      if (pvm->frameCount == FRAMES_MAX) {
          STORE_FRAME();
          runtimeError(pvm, "Stack overflow.");
          return INTERPRET_RUNTIME_ERROR;
      }
      frame->ip = ip;
      frame = &pvm->frames[pvm->frameCount++];
      frame->closure = closure;
      frame->ip = closure->function->chunk.code;
      frame->slots = stackTop - argCount - 1;
      ip = frame->ip;
      DISPATCH();
  }
  
  CASE_OP(OP_CALL) {
      int argCount = READ_BYTE();
      Value callee = stackTop[-argCount - 1];
      if (IS_CLOSURE(callee)) {
          ObjClosure* closure = AS_CLOSURE(callee);
          if (argCount != closure->function->arity) {
              STORE_FRAME();
              runtimeError(pvm, "Expected %d arguments but got %d.", closure->function->arity, argCount);
              return INTERPRET_RUNTIME_ERROR;
          }
          if (pvm->frameCount == FRAMES_MAX) {
              STORE_FRAME();
              runtimeError(pvm, "Stack overflow.");
              return INTERPRET_RUNTIME_ERROR;
          }
          frame->ip = ip; // Save current IP before frame switch
          frame = &pvm->frames[pvm->frameCount++];
          frame->closure = closure;
          frame->ip = closure->function->chunk.code;
          frame->slots = stackTop - argCount - 1;
          ip = frame->ip; // Load new IP
          DISPATCH();
      } else if (IS_NATIVE(callee)) {
          NativeFn native = AS_NATIVE(callee);
          STORE_FRAME();
          pvm->hadRuntimeError = false;
          Value result = native(argCount, stackTop - argCount);
          if (pvm->hadRuntimeError) {
              return INTERPRET_RUNTIME_ERROR;
          }
          LOAD_FRAME();
          stackTop -= argCount + 1;
          PUSH(result);
          DISPATCH();
      } else if (IS_FOREIGN(callee)) {
          ObjForeign* foreign = AS_FOREIGN(callee);
          STORE_FRAME();
          Value result = callForeign(foreign, argCount, stackTop - argCount);
          LOAD_FRAME();
          stackTop -= argCount + 1;
          PUSH(result);
          DISPATCH();
      } else if (IS_CLASS(callee)) {
          STORE_FRAME();
          if (!callValue(callee, argCount, pvm)) {
              return INTERPRET_RUNTIME_ERROR;
          }
          LOAD_FRAME();
          DISPATCH();
      } else if (IS_BOUND_METHOD(callee)) {
          ObjBoundMethod* bound = AS_BOUND_METHOD(callee);
          if (argCount != bound->method->function->arity) {
              STORE_FRAME();
              runtimeError(pvm, "Expected %d arguments but got %d.", bound->method->function->arity, argCount);
              return INTERPRET_RUNTIME_ERROR;
          }
          stackTop[-argCount - 1] = bound->receiver;
          if (pvm->frameCount == FRAMES_MAX) {
               STORE_FRAME();
               runtimeError(pvm, "Stack overflow.");
               return INTERPRET_RUNTIME_ERROR;
          }
          frame->ip = ip;
          frame = &pvm->frames[pvm->frameCount++];
          frame->closure = bound->method;
          frame->ip = bound->method->function->chunk.code;
          frame->slots = stackTop - argCount - 1;
          ip = frame->ip;
          DISPATCH();
      } else if (IS_INTENT(callee)) {
          ObjIntent* intent = AS_INTENT(callee);
          if (argCount != intent->paramCount) {
              STORE_FRAME();
              runtimeError(pvm, "Expected %d arguments for intent %s, but got %d.", intent->paramCount, intent->name->chars, argCount);
              return INTERPRET_RUNTIME_ERROR;
          }
          if (intent->resolverCount == 0) {
              STORE_FRAME();
              runtimeError(pvm, "Intent '%s' has no matching resolvers.", intent->name->chars);
              return INTERPRET_RUNTIME_ERROR;
          }
          if (pvm->frameCount == FRAMES_MAX) {
              STORE_FRAME();
              runtimeError(pvm, "Stack overflow.");
              return INTERPRET_RUNTIME_ERROR;
          }
          // First matching resolver wins, in registration order:
          // a patternless resolver matches anything (legacy); a
          // patterned resolver needs arity equality and every
          // literal position equal to the corresponding argument.
          ObjClosure* closure = NULL;
          for (int ri = 0; ri < intent->resolverCount; ri++) {
              ObjResolver* r = intent->resolvers[ri];
              if (r->patternCount == 0) { closure = r->handler; break; }
              if (r->patternCount != argCount) continue;
              bool matched = true;
              for (int ai = 0; ai < argCount; ai++) {
                  if (r->patterns[ai].isBinder) continue;
                  if (!patternLiteralEquals(r->patterns[ai].literal,
                                            stackTop[-argCount + ai])) {
                      matched = false;
                      break;
                  }
              }
              if (matched) { closure = r->handler; break; }
          }
          if (closure == NULL) {
              STORE_FRAME();
              runtimeError(pvm, "Intent '%s' has no matching resolver.", intent->name->chars);
              return INTERPRET_RUNTIME_ERROR;
          }
          frame->ip = ip;
          frame = &pvm->frames[pvm->frameCount++];
          frame->closure = closure;
          frame->ip = closure->function->chunk.code;
          frame->slots = stackTop - argCount - 1;
          ip = frame->ip;
          DISPATCH();
      } else if (IS_INSTANCE(callee)) {
          STORE_FRAME();
          if (checkInstanceOperator(pvm, callee, "operator()")) {
              ObjString* opStr = copyString("operator()", 10);
              if (!invoke(opStr, argCount, pvm)) {
                  return INTERPRET_RUNTIME_ERROR;
              }
              LOAD_FRAME();
              DISPATCH();
          }
          runtimeError(pvm, "Can only call functions, classes, and foreign functions.");
          return INTERPRET_RUNTIME_ERROR;
      } else {
          STORE_FRAME();
          runtimeError(pvm, "Can only call functions, classes, and foreign functions.");
          return INTERPRET_RUNTIME_ERROR;
      }
  }
  
  CASE_OP(OP_INVOKE) {
      ObjString* method = READ_STRING();
      int argCount = READ_BYTE();
      STORE_FRAME();
      if (!invoke(method, argCount, pvm)) {
          return INTERPRET_RUNTIME_ERROR;
      }
      LOAD_FRAME();
      DISPATCH();
  }
  
  CASE_OP(OP_SUPER_INVOKE) {
      ObjString* method = READ_STRING();
      int argCount = READ_BYTE();
      if (!IS_CLASS(stackTop[-1])) {
          STORE_FRAME();
          runtimeError(pvm, "Superclass must be a class.");
          return INTERPRET_RUNTIME_ERROR;
      }
      Value superVal = *(--stackTop);
      ObjClass* superclass = AS_CLASS(superVal);
      STORE_FRAME();
      if (!invokeFromClass(superclass, method, argCount, pvm)) {
          return INTERPRET_RUNTIME_ERROR;
      }
      LOAD_FRAME();
      DISPATCH();
  }
  
  CASE_OP(OP_CLOSURE) {
      ObjFunction* function = AS_FUNCTION(READ_CONSTANT());
      STORE_FRAME();
      ObjClosure* closure = newClosure(function);
      PUSH(OBJ_VAL(closure));
      for (int i = 0; i < closure->upvalueCount; i++) {
          uint8_t isLocal = READ_BYTE();
          uint8_t index = READ_BYTE();
          if (isLocal) {
              STORE_FRAME();
              closure->upvalues[i] = captureUpvalue(frame->slots + index, pvm);
              LOAD_FRAME();
          } else {
              closure->upvalues[i] = frame->closure->upvalues[index];
          }
      }
      DISPATCH();
  }
  

  CASE_OP(OP_CLOSURE_LONG) {
      uint32_t fnIndex = ip[0] | (ip[1] << 8) | (ip[2] << 16);
      ip += 3;
      ObjFunction* function = AS_FUNCTION(frame->closure->function->chunk.constants.values[fnIndex]);
      STORE_FRAME();
      ObjClosure* closure = newClosure(function);
      PUSH(OBJ_VAL(closure));
      for (int i = 0; i < closure->upvalueCount; i++) {
          uint8_t isLocal = READ_BYTE();
          uint8_t index = READ_BYTE();
          if (isLocal) {
              STORE_FRAME();
              closure->upvalues[i] = captureUpvalue(frame->slots + index, pvm);
              LOAD_FRAME();
          } else {
              closure->upvalues[i] = frame->closure->upvalues[index];
          }
      }
      DISPATCH();
  }
  CASE_OP(OP_CLOSE_UPVALUE) {
      if (pvm->openUpvalues != NULL) {
          STORE_FRAME();
          closeUpvalues(pvm, stackTop - 1);
      }
      stackTop--;
      DISPATCH();
  }
  
  CASE_OP(OP_RETURN) {
      Value result = *(--stackTop);
      if (pvm->openUpvalues != NULL) {
          closeUpvalues(pvm, frame->slots);
      }
      pvm->frameCount--;
      if (pvm->frameCount <= targetFrameCount) {
        pvm->stackTop = stackTop;
        return INTERPRET_OK;
      }
      stackTop = frame->slots;
      PUSH(result);
      frame = &pvm->frames[pvm->frameCount - 1];
      ip = frame->ip;
      DISPATCH();
  }
  
  CASE_OP(OP_CLASS) {
      ObjString* name = READ_STRING();
      STORE_FRAME();
      PUSH(OBJ_VAL(newClass(name)));
      DISPATCH();
  }

  CASE_OP(OP_CLASS_LONG) {
      uint32_t nameIndex = ip[0] | (ip[1] << 8) | (ip[2] << 16);
      ip += 3;
      ObjString* name = AS_STRING(frame->closure->function->chunk.constants.values[nameIndex]);
      STORE_FRAME();
      PUSH(OBJ_VAL(newClass(name)));
      DISPATCH();
  }
    CASE_OP(OP_INHERIT) {
      Value superclass = stackTop[-2];
      if (!IS_CLASS(superclass)) {
        STORE_FRAME();
        runtimeError(pvm, "Superclass must be a class.");
        return INTERPRET_RUNTIME_ERROR;
      }
      ObjClass* subclass = AS_CLASS(stackTop[-1]);
      STORE_FRAME();
      tableAddAll(&AS_CLASS(superclass)->methods, &subclass->methods);
      stackTop--; // Pop subclass, keep superclass
      DISPATCH();
  }
  
  CASE_OP(OP_METHOD) {
      ObjString* name = READ_STRING();
      STORE_FRAME();
      defineMethod(name, pvm);
      LOAD_FRAME();
      DISPATCH();
  }
  

  CASE_OP(OP_METHOD_LONG) {
      uint32_t nameIndex = ip[0] | (ip[1] << 8) | (ip[2] << 16);
      ip += 3;
      ObjString* name = AS_STRING(frame->closure->function->chunk.constants.values[nameIndex]);
      STORE_FRAME();
      defineMethod(name, pvm);
      LOAD_FRAME();
      DISPATCH();
  }
  CASE_OP(OP_USE) {
      ObjString* name = READ_STRING();
      STORE_FRAME();
      Value moduleVal;
      if (!tableGet(&pvm->importer.modules, name, &moduleVal)) {
          void* modPtr = NULL;
          if (!loadModule(&pvm->importer, name->chars, &modPtr)) {
              runtimeError(pvm, "Could not find module '%s'.", name->chars);
              return INTERPRET_RUNTIME_ERROR;
          }
          // After load, module should now be in the import table
          if (!tableGet(&pvm->importer.modules, name, &moduleVal)) {
              moduleVal = NIL_VAL;
          }
      }
      
      // If module is a string, it means it's a file path we need to run
      if (IS_STRING(moduleVal)) {
          ObjString* pathStr = AS_STRING(moduleVal);
          char* source = readFile(pathStr->chars);
          if (source == NULL) {
              runtimeError(pvm, "Could not read module file '%s'.", pathStr->chars);
              return INTERPRET_RUNTIME_ERROR;
          }
          trackSource(pvm, source);
          
          // --- New multi-pass pipeline (matches runFile) ---
          // Step 1: Tokenize
          Scanner modScanner;
          initScanner(&modScanner, source);
          int modTokenCap = 8192;
          Token* modTokens = (Token*)malloc(sizeof(Token) * modTokenCap);
          if (!modTokens) {
              runtimeError(pvm, "Out of memory tokenizing module '%s'.", pathStr->chars);
              return INTERPRET_RUNTIME_ERROR;
          }
          int modTokenCount = 0;
          bool modScanError = false;
          for (;;) {
              Token t = scanToken(&modScanner);
              if (modTokenCount >= modTokenCap) {
                  modTokenCap *= 2;
                  Token* newBuf = (Token*)realloc(modTokens, sizeof(Token) * modTokenCap);
                  if (!newBuf) {
                      free(modTokens);
                      runtimeError(pvm, "Out of memory tokenizing module '%s'.", pathStr->chars);
                      return INTERPRET_RUNTIME_ERROR;
                  }
                  modTokens = newBuf;
              }
              modTokens[modTokenCount++] = t;
              if (t.type == TOKEN_ERROR) { modScanError = true; break; }
              if (t.type == TOKEN_EOF) break;
          }
          if (modScanError) {
              free(modTokens);
              runtimeError(pvm, "Scan error in module '%s'.", pathStr->chars);
              return INTERPRET_COMPILE_ERROR;
          }

          // Step 2: Parse
          Parser modParser;
          initParser(&modParser, modTokens, modTokenCount, source);
          StmtList* modStmts = parse(&modParser);
          if (modParser.hadError || modStmts == NULL || modStmts->count == 0) {
              if (modStmts) freeStmtList(modStmts);
              free(modTokens);
              runtimeError(pvm, "Parse error in module '%s'.", pathStr->chars);
              return INTERPRET_COMPILE_ERROR;
          }

          // Step 3: Optimize AST
          optimizeAST(modStmts);

          // Step 3b: Type check (matches the runFile pipeline in
          // main.c). Module files previously skipped this step, so
          // type errors in libraries surfaced as confusing runtime
          // failures -- or, for wrong-arity calls, not at all.
          {
              TypeChecker modChecker;
              initTypeChecker(&modChecker);
              bool typesOk = checkTypes(&modChecker, modStmts);
              int typeErrors = modChecker.errorCount;
              freeTypeChecker(&modChecker);
              if (!typesOk) {
                  freeStmtList(modStmts);
                  free(modTokens);
                  runtimeError(pvm, "Type checking failed in module '%s' (%d error(s)).",
                               pathStr->chars, typeErrors);
                  return INTERPRET_COMPILE_ERROR;
              }
          }

          // Step 4: Generate bytecode (disable GC across compilation of unrooted chunks)
          size_t savedNextGC = pvm->nextGC;
          pvm->nextGC = (size_t)-1;
          ObjFunction* function = newFunction();
          if (!generateBytecode(modStmts, function)) {
              pvm->nextGC = savedNextGC;
              freeStmtList(modStmts);
              free(modTokens);
              runtimeError(pvm, "Compile error in module '%s'.", pathStr->chars);
              return INTERPRET_COMPILE_ERROR;
          }
          if (!verifyFunction(function, pathStr->chars)) {
              pvm->nextGC = savedNextGC;
              freeStmtList(modStmts);
              free(modTokens);
              runtimeError(pvm, "Bytecode verification failed in module '%s'.", pathStr->chars);
              return INTERPRET_COMPILE_ERROR;
          }
          freeStmtList(modStmts);
          free(modTokens);
          
          push(pvm, OBJ_VAL(function));
          ObjClosure* closure = newClosure(function);
          pop(pvm);
          push(pvm, OBJ_VAL(closure));
          pvm->nextGC = savedNextGC;

          if (pvm->frameCount >= FRAMES_MAX) {
              pop(pvm);
              runtimeError(pvm, "Stack overflow loading module '%s'.", name->chars);
              return INTERPRET_RUNTIME_ERROR;
          }
          
          CallFrame* moduleFrame = &pvm->frames[pvm->frameCount++];
          moduleFrame->closure = closure;
          moduleFrame->ip = function->chunk.code;
          moduleFrame->slots = pvm->stackTop - 1;
          
          const char* prevSource = pvm->source;
          pvm->source = source;
          int tFrameCount = pvm->frameCount - 1;
          InterpretResult res = runEx(pvm, tFrameCount);
          pvm->source = prevSource;
          if (res != INTERPRET_OK) {
              return res;
          }
          
          // Pop closure
          pop(pvm);
          
          // Check if module exported itself
          if (!tableGet(&pvm->importer.modules, name, &moduleVal)) {
              moduleVal = NIL_VAL;
          }
      }
      
      // Bind module to a variable named after the last path segment
      // e.g., std.native.fs -> fs, std.native.path -> path
      char* lastSegment = strrchr(name->chars, '.');
      if (lastSegment) {
          lastSegment++;
      } else {
          lastSegment = name->chars;
      }
      ObjString* bindName = copyString(lastSegment, (int)strlen(lastSegment));
      push(pvm, OBJ_VAL(bindName));
      push(pvm, moduleVal);
      // Bind only real module objects. File modules (std/lib/*.prox)
      // leave a path string (or null) in the importer table under
      // their name; binding that would clobber the native-module
      // binding (e.g. `json`) established by the lib file's own
      // internal `use std.native.json`, breaking every std.lib
      // wrapper when imported on its own. Classes/functions from lib
      // files are globals in their own right and need no binding.
      if (IS_MODULE(moduleVal)) {
          tableSet(&pvm->globals, bindName, moduleVal);
      }
      pop(pvm);
      pop(pvm);
      LOAD_FRAME();
      DISPATCH();
  }
  

  CASE_OP(OP_USE_LONG) {
      uint32_t nameIndex = ip[0] | (ip[1] << 8) | (ip[2] << 16);
      ip += 3;
      ObjString* name = AS_STRING(frame->closure->function->chunk.constants.values[nameIndex]);
      STORE_FRAME();
      Value moduleVal;
      if (!tableGet(&pvm->importer.modules, name, &moduleVal)) {
          void* modPtr = NULL;
          if (!loadModule(&pvm->importer, name->chars, &modPtr)) {
              runtimeError(pvm, "Could not find module '%s'.", name->chars);
              return INTERPRET_RUNTIME_ERROR;
          }
          // After load, module should now be in the import table
          if (!tableGet(&pvm->importer.modules, name, &moduleVal)) {
              moduleVal = NIL_VAL;
          }
      }
      
      // If module is a string, it means it's a file path we need to run
      if (IS_STRING(moduleVal)) {
          ObjString* pathStr = AS_STRING(moduleVal);
          char* source = readFile(pathStr->chars);
          if (source == NULL) {
              runtimeError(pvm, "Could not read module file '%s'.", pathStr->chars);
              return INTERPRET_RUNTIME_ERROR;
          }
          trackSource(pvm, source);
          
          // --- New multi-pass pipeline (matches runFile) ---
          // Step 1: Tokenize
          Scanner modScanner;
          initScanner(&modScanner, source);
          int modTokenCap = 8192;
          Token* modTokens = (Token*)malloc(sizeof(Token) * modTokenCap);
          if (!modTokens) {
              runtimeError(pvm, "Out of memory tokenizing module '%s'.", pathStr->chars);
              return INTERPRET_RUNTIME_ERROR;
          }
          int modTokenCount = 0;
          bool modScanError = false;
          for (;;) {
              Token t = scanToken(&modScanner);
              if (modTokenCount >= modTokenCap) {
                  modTokenCap *= 2;
                  Token* newBuf = (Token*)realloc(modTokens, sizeof(Token) * modTokenCap);
                  if (!newBuf) {
                      free(modTokens);
                      runtimeError(pvm, "Out of memory tokenizing module '%s'.", pathStr->chars);
                      return INTERPRET_RUNTIME_ERROR;
                  }
                  modTokens = newBuf;
              }
              modTokens[modTokenCount++] = t;
              if (t.type == TOKEN_ERROR) { modScanError = true; break; }
              if (t.type == TOKEN_EOF) break;
          }
          if (modScanError) {
              free(modTokens);
              runtimeError(pvm, "Scan error in module '%s'.", pathStr->chars);
              return INTERPRET_COMPILE_ERROR;
          }

          // Step 2: Parse
          Parser modParser;
          initParser(&modParser, modTokens, modTokenCount, source);
          StmtList* modStmts = parse(&modParser);
          if (modParser.hadError || modStmts == NULL || modStmts->count == 0) {
              if (modStmts) freeStmtList(modStmts);
              free(modTokens);
              runtimeError(pvm, "Parse error in module '%s'.", pathStr->chars);
              return INTERPRET_COMPILE_ERROR;
          }

          // Step 3: Optimize AST
          optimizeAST(modStmts);

          // Step 3b: Type check (matches the runFile pipeline in
          // main.c). Module files previously skipped this step, so
          // type errors in libraries surfaced as confusing runtime
          // failures -- or, for wrong-arity calls, not at all.
          {
              TypeChecker modChecker;
              initTypeChecker(&modChecker);
              bool typesOk = checkTypes(&modChecker, modStmts);
              int typeErrors = modChecker.errorCount;
              freeTypeChecker(&modChecker);
              if (!typesOk) {
                  freeStmtList(modStmts);
                  free(modTokens);
                  runtimeError(pvm, "Type checking failed in module '%s' (%d error(s)).",
                               pathStr->chars, typeErrors);
                  return INTERPRET_COMPILE_ERROR;
              }
          }

          // Step 4: Generate bytecode (disable GC across compilation of unrooted chunks)
          size_t savedNextGC = pvm->nextGC;
          pvm->nextGC = (size_t)-1;
          ObjFunction* function = newFunction();
          if (!generateBytecode(modStmts, function)) {
              pvm->nextGC = savedNextGC;
              freeStmtList(modStmts);
              free(modTokens);
              runtimeError(pvm, "Compile error in module '%s'.", pathStr->chars);
              return INTERPRET_COMPILE_ERROR;
          }
          if (!verifyFunction(function, pathStr->chars)) {
              pvm->nextGC = savedNextGC;
              freeStmtList(modStmts);
              free(modTokens);
              runtimeError(pvm, "Bytecode verification failed in module '%s'.", pathStr->chars);
              return INTERPRET_COMPILE_ERROR;
          }
          freeStmtList(modStmts);
          free(modTokens);
          
          push(pvm, OBJ_VAL(function));
          ObjClosure* closure = newClosure(function);
          pop(pvm);
          push(pvm, OBJ_VAL(closure));
          pvm->nextGC = savedNextGC;

          if (pvm->frameCount >= FRAMES_MAX) {
              pop(pvm);
              runtimeError(pvm, "Stack overflow loading module '%s'.", name->chars);
              return INTERPRET_RUNTIME_ERROR;
          }
          
          CallFrame* moduleFrame = &pvm->frames[pvm->frameCount++];
          moduleFrame->closure = closure;
          moduleFrame->ip = function->chunk.code;
          moduleFrame->slots = pvm->stackTop - 1;
          
          const char* prevSource = pvm->source;
          pvm->source = source;
          int tFrameCount = pvm->frameCount - 1;
          InterpretResult res = runEx(pvm, tFrameCount);
          pvm->source = prevSource;
          if (res != INTERPRET_OK) {
              return res;
          }
          
          // Pop closure
          pop(pvm);
          
          // Check if module exported itself
          if (!tableGet(&pvm->importer.modules, name, &moduleVal)) {
              moduleVal = NIL_VAL;
          }
      }
      
      // Bind module to a variable named after the last path segment
      // e.g., std.native.fs -> fs, std.native.path -> path
      char* lastSegment = strrchr(name->chars, '.');
      if (lastSegment) {
          lastSegment++;
      } else {
          lastSegment = name->chars;
      }
      ObjString* bindName = copyString(lastSegment, (int)strlen(lastSegment));
      push(pvm, OBJ_VAL(bindName));
      push(pvm, moduleVal);
      // Bind only real module objects. File modules (std/lib/*.prox)
      // leave a path string (or null) in the importer table under
      // their name; binding that would clobber the native-module
      // binding (e.g. `json`) established by the lib file's own
      // internal `use std.native.json`, breaking every std.lib
      // wrapper when imported on its own. Classes/functions from lib
      // files are globals in their own right and need no binding.
      if (IS_MODULE(moduleVal)) {
          tableSet(&pvm->globals, bindName, moduleVal);
      }
      pop(pvm);
      pop(pvm);
      LOAD_FRAME();
      DISPATCH();
  }
    CASE_OP(OP_INTERFACE) {
        ObjString* name = AS_STRING(READ_CONSTANT());
        STORE_FRAME();
        PUSH(OBJ_VAL(newInterface(name)));
        DISPATCH();
    }
    

    CASE_OP(OP_INTERFACE_LONG) {
        uint32_t nameIndex = ip[0] | (ip[1] << 8) | (ip[2] << 16);
        ip += 3;
        ObjString* name = AS_STRING(frame->closure->function->chunk.constants.values[nameIndex]);
        STORE_FRAME();
        PUSH(OBJ_VAL(newInterface(name)));
        DISPATCH();
    }
    CASE_OP(OP_TRAIT) {
        ObjString* name = AS_STRING(READ_CONSTANT());
        STORE_FRAME();
        PUSH(OBJ_VAL(newInterface(name)));
        DISPATCH();
    }
  

    CASE_OP(OP_TRAIT_LONG) {
        uint32_t nameIndex = ip[0] | (ip[1] << 8) | (ip[2] << 16);
        ip += 3;
        ObjString* name = AS_STRING(frame->closure->function->chunk.constants.values[nameIndex]);
        STORE_FRAME();
        PUSH(OBJ_VAL(newInterface(name)));
        DISPATCH();
    }
  CASE_OP(OP_IMPLEMENT) {
      Value interfaceVal = stackTop[-1];
      Value classVal = stackTop[-2];
      if (!IS_INTERFACE(interfaceVal) || !IS_CLASS(classVal)) {
          STORE_FRAME();
          runtimeError(pvm, "Expected interface and class.");
          return INTERPRET_RUNTIME_ERROR;
      }
      ObjClass* klass = AS_CLASS(classVal);
      STORE_FRAME();
      klass->interfaces = GROW_ARRAY(pvm, Value, klass->interfaces, klass->interfaceCount, klass->interfaceCount + 1);
      klass->interfaces[klass->interfaceCount++] = interfaceVal;
      stackTop--;
      DISPATCH();
  }
  
  CASE_OP(OP_TRY) {
      (void)READ_SHORT();
      DISPATCH();
  }
  CASE_OP(OP_CATCH)
  CASE_OP(OP_END_TRY) {
      DISPATCH();
  }

  CASE_OP(OP_THROW) {
      // The thrown value stays on the stack until a handler claims
      // it; raiseException unwinds past it and re-pushes it as the
      // catch value. With no handler this becomes an uncaught
      // exception runtime error.
      STORE_FRAME();
      if (raiseException(pvm, stackTop[-1])) {
          LOAD_FRAME();
          DISPATCH();
      }
      {
          Value thrown = *(--stackTop);
          if (IS_STRING(thrown)) {
              runtimeError(pvm, "Uncaught exception: %s", AS_STRING(thrown)->chars);
          } else {
              runtimeError(pvm, "Uncaught exception");
          }
          return INTERPRET_RUNTIME_ERROR;
      }
  }
  
  CASE_OP(OP_ACTOR_SEND) {
      STORE_FRAME();
      if (!actorDispatch(pvm, false)) {
          return INTERPRET_RUNTIME_ERROR;
      }
      LOAD_FRAME();
      DISPATCH();
  }

  CASE_OP(OP_ACTOR_REQUEST) {
      STORE_FRAME();
      if (!actorDispatch(pvm, true)) {
          return INTERPRET_RUNTIME_ERROR;
      }
      LOAD_FRAME();
      DISPATCH();
  }

  CASE_OP(OP_MAKE_FOREIGN) {
      if (!IS_STRING(stackTop[-1]) || !IS_STRING(stackTop[-2])) {
          STORE_FRAME();
          runtimeError(pvm, "Foreign symbol and library name must be strings.");
          return INTERPRET_RUNTIME_ERROR;
      }
      ObjString* symbol = AS_STRING(stackTop[-1]);
      ObjString* libName = AS_STRING(stackTop[-2]);
      STORE_FRAME();
      ObjForeign* foreign = loadForeign(libName, symbol);
      if (foreign == NULL) {
          runtimeError(pvm, "Failed to load foreign symbol '%s' from '%s'.", symbol->chars, libName->chars);
          return INTERPRET_RUNTIME_ERROR;
      }
      stackTop -= 2;
      PUSH(OBJ_VAL(foreign));
      DISPATCH();
  }
  
  CASE_OP(OP_POWER) {
      if (IS_NUMBER(stackTop[-1]) && IS_NUMBER(stackTop[-2])) {
          double b = AS_NUMBER(*(--stackTop));
          double a = AS_NUMBER(*(--stackTop));
          PUSH(NUMBER_VAL(pow(a, b)));
      } else if (IS_INSTANCE(stackTop[-2])) {
          STORE_FRAME();
          if (checkInstanceOperator(pvm, stackTop[-2], "operator**")) {
              ObjString* opStr = copyString("operator**", 10);
              if (!invoke(opStr, 1, pvm)) {
                  return INTERPRET_RUNTIME_ERROR;
              }
              LOAD_FRAME();
          } else {
              runtimeError(pvm, "Operands must be numbers.");
              return INTERPRET_RUNTIME_ERROR;
          }
      } else {
          STORE_FRAME();
          runtimeError(pvm, "Operands must be numbers.");
          return INTERPRET_RUNTIME_ERROR;
      }
      DISPATCH();
  }

  CASE_OP(OP_MODULO) {
      if (IS_NUMBER(stackTop[-1]) && IS_NUMBER(stackTop[-2])) {
          double b = AS_NUMBER(*(--stackTop));
          if (b == 0) {
              STORE_FRAME();
              runtimeError(pvm, "Modulo by zero.");
              return INTERPRET_RUNTIME_ERROR;
          }
          double a = AS_NUMBER(*(--stackTop));
          int64_t ia = 0, ib = 0;
          if (doubleToInt64Checked(a, &ia) && doubleToInt64Checked(b, &ib) &&
              (double)ia == a && (double)ib == b) {
              if (ib == -1) {
                  PUSH(NUMBER_VAL(0.0));
              } else {
                  PUSH(NUMBER_VAL((double)(ia % ib)));
              }
          } else {
              PUSH(NUMBER_VAL(fmod(a, b)));
          }
      } else if (IS_INSTANCE(stackTop[-2])) {
          STORE_FRAME();
          if (checkInstanceOperator(pvm, stackTop[-2], "operator%")) {
              ObjString* opStr = copyString("operator%", 9);
              if (!invoke(opStr, 1, pvm)) {
                  return INTERPRET_RUNTIME_ERROR;
              }
              LOAD_FRAME();
          } else {
              runtimeError(pvm, "Operands must be numbers.");
              return INTERPRET_RUNTIME_ERROR;
          }
      } else {
          STORE_FRAME();
          runtimeError(pvm, "Operands must be numbers.");
          return INTERPRET_RUNTIME_ERROR;
      }
      DISPATCH();
  }
  
  CASE_OP(OP_BIT_AND) {
      uint32_t a = 0, b = 0;
      if (!IS_NUMBER(stackTop[-1]) || !IS_NUMBER(stackTop[-2]) ||
          !doubleToBitU32Checked(AS_NUMBER(stackTop[-2]), &a) ||
          !doubleToBitU32Checked(AS_NUMBER(stackTop[-1]), &b)) {
          STORE_FRAME();
          runtimeError(pvm, "Operands must be 32-bit integer numbers.");
          return INTERPRET_RUNTIME_ERROR;
      }
      stackTop -= 2;
      PUSH(NUMBER_VAL(u32ToSignedDouble(a & b)));
      DISPATCH();
  }
  
  CASE_OP(OP_BIT_OR) {
      uint32_t a = 0, b = 0;
      if (!IS_NUMBER(stackTop[-1]) || !IS_NUMBER(stackTop[-2]) ||
          !doubleToBitU32Checked(AS_NUMBER(stackTop[-2]), &a) ||
          !doubleToBitU32Checked(AS_NUMBER(stackTop[-1]), &b)) {
          STORE_FRAME();
          runtimeError(pvm, "Operands must be 32-bit integer numbers.");
          return INTERPRET_RUNTIME_ERROR;
      }
      stackTop -= 2;
      PUSH(NUMBER_VAL(u32ToSignedDouble(a | b)));
      DISPATCH();
  }
  
  CASE_OP(OP_BIT_XOR) {
      uint32_t a = 0, b = 0;
      if (!IS_NUMBER(stackTop[-1]) || !IS_NUMBER(stackTop[-2]) ||
          !doubleToBitU32Checked(AS_NUMBER(stackTop[-2]), &a) ||
          !doubleToBitU32Checked(AS_NUMBER(stackTop[-1]), &b)) {
          STORE_FRAME();
          runtimeError(pvm, "Operands must be 32-bit integer numbers.");
          return INTERPRET_RUNTIME_ERROR;
      }
      stackTop -= 2;
      PUSH(NUMBER_VAL(u32ToSignedDouble(a ^ b)));
      DISPATCH();
  }
  
  CASE_OP(OP_BIT_NOT) {
      uint32_t a = 0;
      if (!IS_NUMBER(stackTop[-1]) || !doubleToBitU32Checked(AS_NUMBER(stackTop[-1]), &a)) {
          STORE_FRAME();
          runtimeError(pvm, "Operand must be a 32-bit integer number.");
          return INTERPRET_RUNTIME_ERROR;
      }
      stackTop--;
      PUSH(NUMBER_VAL(u32ToSignedDouble(~a)));
      DISPATCH();
  }
  
  CASE_OP(OP_LEFT_SHIFT) {
      uint32_t a = 0;
      int b = 0;
      if (!IS_NUMBER(stackTop[-1]) || !IS_NUMBER(stackTop[-2]) ||
          !doubleToBitU32Checked(AS_NUMBER(stackTop[-2]), &a) ||
          !doubleToIntChecked(AS_NUMBER(stackTop[-1]), &b)) {
          STORE_FRAME();
          runtimeError(pvm, "Operands must be 32-bit integer numbers.");
          return INTERPRET_RUNTIME_ERROR;
      }
      if (b < 0 || b >= 32) {
          STORE_FRAME();
          runtimeError(pvm, "Shift amount must be between 0 and 31.");
          return INTERPRET_RUNTIME_ERROR;
      }
      stackTop -= 2;
      PUSH(NUMBER_VAL((double)(a << b)));
      DISPATCH();
  }
  
  CASE_OP(OP_RIGHT_SHIFT) {
      uint32_t a = 0;
      int b = 0;
      if (!IS_NUMBER(stackTop[-1]) || !IS_NUMBER(stackTop[-2]) ||
          !doubleToBitU32Checked(AS_NUMBER(stackTop[-2]), &a) ||
          !doubleToIntChecked(AS_NUMBER(stackTop[-1]), &b)) {
          STORE_FRAME();
          runtimeError(pvm, "Operands must be 32-bit integer numbers.");
          return INTERPRET_RUNTIME_ERROR;
      }
      if (b < 0 || b >= 32) {
          STORE_FRAME();
          runtimeError(pvm, "Shift amount must be between 0 and 31.");
          return INTERPRET_RUNTIME_ERROR;
      }
      stackTop -= 2;
      PUSH(NUMBER_VAL((double)(a >> b)));
      DISPATCH();
  }
  
  CASE_OP(OP_MAT_MUL) {
      Value bVal = stackTop[-1];
      Value aVal = stackTop[-2];
      if (IS_INSTANCE(aVal)) {
          STORE_FRAME();
          if (checkInstanceOperator(pvm, aVal, "operator@")) {
              ObjString* opStr = copyString("operator@", 9);
              if (!invoke(opStr, 1, pvm)) {
                  return INTERPRET_RUNTIME_ERROR;
              }
              LOAD_FRAME();
              DISPATCH();
          }
          runtimeError(pvm, "Operands for '@' must be Tensors.");
          return INTERPRET_RUNTIME_ERROR;
      }
      if (!IS_TENSOR(aVal) || !IS_TENSOR(bVal)) {
          STORE_FRAME();
          runtimeError(pvm, "Operands for '@' must be Tensors.");
          return INTERPRET_RUNTIME_ERROR;
      }
      ObjTensor *a = AS_TENSOR(aVal);
      ObjTensor *b = AS_TENSOR(bVal);
      if (a->dimCount == 1 && b->dimCount == 1) {
          if (a->dims[0] != b->dims[0]) {
              STORE_FRAME();
              runtimeError(pvm, "Vector length mismatch.");
              return INTERPRET_RUNTIME_ERROR;
          }
          double dot = 0;
          for (int i = 0; i < a->dims[0]; i++) dot += a->data[i] * b->data[i];
          stackTop -= 2;
          PUSH(NUMBER_VAL(dot));
          DISPATCH();
      }
      if (a->dimCount != 2 || b->dimCount != 2 || a->dims[1] != b->dims[0]) {
          STORE_FRAME();
          runtimeError(pvm, "Incompatible tensor dimensions for '@'.");
          return INTERPRET_RUNTIME_ERROR;
      }
      int outDims[] = {a->dims[0], b->dims[1]};
      STORE_FRAME();
      ObjTensor *res = newTensor(2, outDims, NULL);
      PUSH(OBJ_VAL(res));
      for (int i = 0; i < a->dims[0]; i++) {
          for (int k = 0; k < a->dims[1]; k++) {
              double val_a = a->data[i * a->dims[1] + k];
              for (int j = 0; j < b->dims[1]; j++) {
                  res->data[i * b->dims[1] + j] += val_a * b->data[k * b->dims[1] + j];
              }
          }
      }
      Value resVal = *(--stackTop);
      stackTop -= 2;
      PUSH(resVal);
      DISPATCH();
  }
  
  CASE_OP(OP_MAKE_TENSOR) {
      int dimCount = READ_BYTE();
      uint32_t elementCount = 0;
      elementCount |= ((uint32_t)*ip++);
      elementCount |= ((uint32_t)*ip++ << 8);
      elementCount |= ((uint32_t)*ip++ << 16);
      elementCount |= ((uint32_t)*ip++ << 24);
      int dims[256]; 
      int totalSize = (dimCount > 0) ? 1 : 0;
      for (int i = 0; i < dimCount; i++) {
           uint32_t d = 0;
           d |= ((uint32_t)*ip++); 
           d |= ((uint32_t)*ip++ << 8);
           d |= ((uint32_t)*ip++ << 16); 
           d |= ((uint32_t)*ip++ << 24);
           dims[i] = (int)d;
           
           if (dims[i] < 0 || dims[i] > 1000000) {
               STORE_FRAME();
               runtimeError(pvm, "Tensor dimension too large.");
               return INTERPRET_RUNTIME_ERROR;
           }
           
           long long newSize = (long long)totalSize * dims[i];
           if (newSize > 100000000) { 
               STORE_FRAME();
               runtimeError(pvm, "Tensor total size exceeds limit.");
               return INTERPRET_RUNTIME_ERROR;
           }
           totalSize = (int)newSize;
      }
      STORE_FRAME();
      ObjTensor *tensor = newTensor(dimCount, dims, NULL);
      PUSH(OBJ_VAL(tensor)); 
      if (elementCount == (uint32_t)totalSize && totalSize > 0) {
          if ((size_t)(stackTop - pvm->stack) < (size_t)totalSize + 1) {
              STORE_FRAME();
              runtimeError(pvm, "Stack underflow building tensor.");
              return INTERPRET_RUNTIME_ERROR;
          }
          for (int i = totalSize - 1; i >= 0; i--) {
              Value val = stackTop[-2 - (totalSize - 1 - i)];
              tensor->data[i] = IS_NUMBER(val) ? AS_NUMBER(val) : 0;
          }
          Value res = *(--stackTop);
          stackTop -= totalSize;
          PUSH(res);
      } else if (elementCount > 0) {
          size_t popCount = (size_t)elementCount;
          if ((size_t)(stackTop - pvm->stack) >= popCount + 1) {
              Value res = *(--stackTop);
              stackTop -= popCount;
              PUSH(res);
          }
      }
      DISPATCH();
  }

  CASE_OP(OP_UNWRAP) {
      Value val = stackTop[-1];
      if (IS_INSTANCE(val)) {
          ObjInstance* instance = AS_INSTANCE(val);
          Value isOkVal = NIL_VAL;
          STORE_FRAME();
          ObjString* isOkStr = copyString("isOk", 4);
          if (tableGet(&instance->fields, isOkStr, &isOkVal)) {
              if (IS_BOOL(isOkVal) && !AS_BOOL(isOkVal)) {
                  closeUpvalues(pvm, frame->slots);
                  Value result = *(--stackTop);
                  pvm->frameCount--;
                  if (pvm->frameCount <= targetFrameCount) {
                    pvm->stackTop = stackTop;
                    return INTERPRET_OK;
                  }
                  stackTop = frame->slots;
                  PUSH(result);
                  frame = &pvm->frames[pvm->frameCount - 1];
                  ip = frame->ip;
                  DISPATCH();
              } else {
                  Value okVal = NIL_VAL;
                  ObjString* valStr = copyString("value", 5);
                  tableGet(&instance->fields, valStr, &okVal);
                  stackTop--; // POP
                  PUSH(okVal);
                  DISPATCH();
              }
          }
          
          Value hasValueVal = NIL_VAL;
          ObjString* hasValueStr = copyString("hasValue", 8);
          if (tableGet(&instance->fields, hasValueStr, &hasValueVal)) {
              if (IS_BOOL(hasValueVal) && !AS_BOOL(hasValueVal)) {
                  closeUpvalues(pvm, frame->slots);
                  Value result = *(--stackTop);
                  pvm->frameCount--;
                  if (pvm->frameCount <= targetFrameCount) {
                    pvm->stackTop = stackTop;
                    return INTERPRET_OK;
                  }
                  stackTop = frame->slots;
                  PUSH(result);
                  frame = &pvm->frames[pvm->frameCount - 1];
                  ip = frame->ip;
                  DISPATCH();
              } else {
                  Value someVal = NIL_VAL;
                  ObjString* valStr = copyString("value", 5);
                  tableGet(&instance->fields, valStr, &someVal);
                  stackTop--; // POP
                  PUSH(someVal);
                  DISPATCH();
              }
          }
      }
      STORE_FRAME();
      runtimeError(pvm, "Attempted to use '?' operator on a value that is neither Result nor Option.");
      return INTERPRET_RUNTIME_ERROR;
  }
  
  CASE_OP(OP_CONTEXT) {
      ObjString* name = READ_STRING();
      STORE_FRAME();
      PUSH(OBJ_VAL(newContext(name)));
      DISPATCH();
  }
  

  CASE_OP(OP_CONTEXT_LONG) {
      uint32_t nameIndex = ip[0] | (ip[1] << 8) | (ip[2] << 16);
      ip += 3;
      ObjString* name = AS_STRING(frame->closure->function->chunk.constants.values[nameIndex]);
      STORE_FRAME();
      PUSH(OBJ_VAL(newContext(name)));
      DISPATCH();
  }
  CASE_OP(OP_LAYER) {
      ObjString* name = READ_STRING();
      STORE_FRAME();
      ObjLayer* layer = newLayer(name);
      PUSH(OBJ_VAL(layer));
      // Register into the context below, if any. At top level
      // there may be nothing below (stackTop-2 would read out of
      // bounds); the layer is then bound by OP_DEFINE_GLOBAL.
      if (stackTop - 2 >= pvm->stack && IS_CONTEXT(stackTop[-2])) {
          STORE_FRAME();
          tableSet(&AS_CONTEXT(stackTop[-2])->layers, name, OBJ_VAL(layer));
      }
      DISPATCH();
  }
  

  CASE_OP(OP_LAYER_LONG) {
      uint32_t nameIndex = ip[0] | (ip[1] << 8) | (ip[2] << 16);
      ip += 3;
      ObjString* name = AS_STRING(frame->closure->function->chunk.constants.values[nameIndex]);
      STORE_FRAME();
      ObjLayer* layer = newLayer(name);
      PUSH(OBJ_VAL(layer));
      // Register into the context below, if any. At top level
      // there may be nothing below (stackTop-2 would read out of
      // bounds); the layer is then bound by OP_DEFINE_GLOBAL.
      if (stackTop - 2 >= pvm->stack && IS_CONTEXT(stackTop[-2])) {
          STORE_FRAME();
          tableSet(&AS_CONTEXT(stackTop[-2])->layers, name, OBJ_VAL(layer));
      }
      DISPATCH();
  }
  CASE_OP(OP_ACTIVATE) {
      Value contextVal = *(--stackTop);
      if (IS_LAYER(contextVal)) {
          // Activating a bare layer: wrap it in a temporary
          // context so contextual dispatch finds its methods.
          // (The layer value itself stays rooted via its global.)
          ObjLayer* layer = AS_LAYER(contextVal);
          STORE_FRAME();
          ObjContext* tempContext = newContext(layer->name);
          tableSet(&tempContext->layers, layer->name, contextVal);
          contextVal = OBJ_VAL(tempContext);
      }
      if (!IS_CONTEXT(contextVal)) {
          STORE_FRAME();
          runtimeError(pvm, "Can only activate contexts.");
          return INTERPRET_RUNTIME_ERROR;
      }
      if (pvm->activeContextCount >= 64) {
          STORE_FRAME();
          runtimeError(pvm, "Context overflow.");
          return INTERPRET_RUNTIME_ERROR;
      }
      pvm->activeContextStack[pvm->activeContextCount++] = AS_CONTEXT(contextVal);
      DISPATCH();
  }
  
  CASE_OP(OP_END_ACTIVATE) {
      if (pvm->activeContextCount > 0) pvm->activeContextCount--;
      DISPATCH();
  }
  
  CASE_OP(OP_INTENT) {
      ObjString* name = READ_STRING();
      uint32_t pCount = 0;
      pCount |= ((uint32_t)*ip++);
      pCount |= ((uint32_t)*ip++ << 8);
      pCount |= ((uint32_t)*ip++ << 16);
      pCount |= ((uint32_t)*ip++ << 24);
      STORE_FRAME();
      PUSH(OBJ_VAL(newIntent(name, (int)pCount)));
      DISPATCH();
  }
  

  CASE_OP(OP_INTENT_LONG) {
      uint32_t nameIndex = ip[0] | (ip[1] << 8) | (ip[2] << 16);
      ip += 3;
      ObjString* name = AS_STRING(frame->closure->function->chunk.constants.values[nameIndex]);
      uint32_t pCount = 0;
      pCount |= ((uint32_t)*ip++);
      pCount |= ((uint32_t)*ip++ << 8);
      pCount |= ((uint32_t)*ip++ << 16);
      pCount |= ((uint32_t)*ip++ << 24);
      STORE_FRAME();
      PUSH(OBJ_VAL(newIntent(name, (int)pCount)));
      DISPATCH();
  }
  CASE_OP(OP_RESOLVER) {
      ObjString* name = READ_STRING();
      uint32_t targetConst = 0;
      targetConst |= ((uint32_t)*ip++);
      targetConst |= ((uint32_t)*ip++ << 8);
      targetConst |= ((uint32_t)*ip++ << 16);
      targetConst |= ((uint32_t)*ip++ << 24);
      
      Value handlerVal = stackTop[-1];
      STORE_FRAME();
      
      if (!IS_CLOSURE(handlerVal)) {
          runtimeError(pvm, "Resolver handler must be a closure.");
          return INTERPRET_RUNTIME_ERROR;
      }
      
      ObjClosure* handler = AS_CLOSURE(handlerVal);

      // Resolver patterns: count then one int32 per position
      // (0 = binder, else constantIndex+1 for a literal pattern).
      uint32_t patCount = 0;
      patCount |= ((uint32_t)*ip++);
      patCount |= ((uint32_t)*ip++ << 8);
      patCount |= ((uint32_t)*ip++ << 16);
      patCount |= ((uint32_t)*ip++ << 24);
      ResolverPattern* patterns = NULL;
      if (patCount > 0) {
          patterns = GROW_ARRAY(pvm, ResolverPattern, NULL, 0, (int)patCount);
          for (uint32_t pi = 0; pi < patCount; pi++) {
              uint32_t enc = 0;
              enc |= ((uint32_t)*ip++);
              enc |= ((uint32_t)*ip++ << 8);
              enc |= ((uint32_t)*ip++ << 16);
              enc |= ((uint32_t)*ip++ << 24);
              if (enc == 0) {
                  patterns[pi].isBinder = true;
                  patterns[pi].literal = NIL_VAL;
              } else if (enc - 1 >= (uint32_t)frame->closure->function->chunk.constants.count) {
                  reallocate(pvm, patterns, sizeof(ResolverPattern) * patCount, 0);
                  runtimeError(pvm, "Resolver pattern constant out of bounds.");
                  return INTERPRET_RUNTIME_ERROR;
              } else {
                  patterns[pi].isBinder = false;
                  patterns[pi].literal =
                      frame->closure->function->chunk.constants.values[enc - 1];
              }
          }
      }
      ObjString* targetIntentName = AS_STRING(frame->closure->function->chunk.constants.values[targetConst]);
      
      Value intentVal;
      ObjResolver* resolver = newResolver(name, (int)targetConst, handler, patterns, (int)patCount);
      if (tableGet(&pvm->globals, targetIntentName, &intentVal) && IS_INTENT(intentVal)) {
          ObjIntent* intent = AS_INTENT(intentVal);
          intentAddResolver(intent, resolver);
      } else {
          runtimeError(pvm, "Target intent '%s' not found.", targetIntentName->chars);
          return INTERPRET_RUNTIME_ERROR;
      }
      stackTop--;
      PUSH(OBJ_VAL(resolver));
      DISPATCH();
  }


  CASE_OP(OP_RESOLVER_LONG) {
      uint32_t nameIndex = ip[0] | (ip[1] << 8) | (ip[2] << 16);
      ip += 3;
      ObjString* name = AS_STRING(frame->closure->function->chunk.constants.values[nameIndex]);
      uint32_t targetConst = 0;
      targetConst |= ((uint32_t)*ip++);
      targetConst |= ((uint32_t)*ip++ << 8);
      targetConst |= ((uint32_t)*ip++ << 16);
      targetConst |= ((uint32_t)*ip++ << 24);
      
      Value handlerVal = stackTop[-1];
      STORE_FRAME();
      
      if (!IS_CLOSURE(handlerVal)) {
          runtimeError(pvm, "Resolver handler must be a closure.");
          return INTERPRET_RUNTIME_ERROR;
      }
      
      ObjClosure* handler = AS_CLOSURE(handlerVal);

      // Resolver patterns: count then one int32 per position
      // (0 = binder, else constantIndex+1 for a literal pattern).
      uint32_t patCount = 0;
      patCount |= ((uint32_t)*ip++);
      patCount |= ((uint32_t)*ip++ << 8);
      patCount |= ((uint32_t)*ip++ << 16);
      patCount |= ((uint32_t)*ip++ << 24);
      ResolverPattern* patterns = NULL;
      if (patCount > 0) {
          patterns = GROW_ARRAY(pvm, ResolverPattern, NULL, 0, (int)patCount);
          for (uint32_t pi = 0; pi < patCount; pi++) {
              uint32_t enc = 0;
              enc |= ((uint32_t)*ip++);
              enc |= ((uint32_t)*ip++ << 8);
              enc |= ((uint32_t)*ip++ << 16);
              enc |= ((uint32_t)*ip++ << 24);
              if (enc == 0) {
                  patterns[pi].isBinder = true;
                  patterns[pi].literal = NIL_VAL;
              } else if (enc - 1 >= (uint32_t)frame->closure->function->chunk.constants.count) {
                  reallocate(pvm, patterns, sizeof(ResolverPattern) * patCount, 0);
                  runtimeError(pvm, "Resolver pattern constant out of bounds.");
                  return INTERPRET_RUNTIME_ERROR;
              } else {
                  patterns[pi].isBinder = false;
                  patterns[pi].literal =
                      frame->closure->function->chunk.constants.values[enc - 1];
              }
          }
      }
      ObjString* targetIntentName = AS_STRING(frame->closure->function->chunk.constants.values[targetConst]);
      
      Value intentVal;
      ObjResolver* resolver = newResolver(name, (int)targetConst, handler, patterns, (int)patCount);
      if (tableGet(&pvm->globals, targetIntentName, &intentVal) && IS_INTENT(intentVal)) {
          ObjIntent* intent = AS_INTENT(intentVal);
          intentAddResolver(intent, resolver);
      } else {
          runtimeError(pvm, "Target intent '%s' not found.", targetIntentName->chars);
          return INTERPRET_RUNTIME_ERROR;
      }
      stackTop--;
      PUSH(OBJ_VAL(resolver));
      DISPATCH();
  }
  CASE_OP(OP_HALT) {
      pvm->stackTop = stackTop;
      return INTERPRET_OK;
  }

#ifdef __GNUC__
  trap: {
      STORE_FRAME();
      uint8_t badOp = (frame->ip > frame->closure->function->chunk.code) ? frame->ip[-1] : 0;
      runtimeError(pvm, "Unknown opcode %d.", badOp);
      return INTERPRET_RUNTIME_ERROR;
  }
#endif

  // End of opcodes
#ifndef __GNUC__
    default:
      runtimeError(pvm, "Unknown opcode %d.", instruction);
      return INTERPRET_RUNTIME_ERROR;
    }
  }
#endif


#undef READ_BYTE
#undef READ_SHORT
#undef READ_CONSTANT
#undef READ_STRING
#undef PUSH
#undef DISPATCH
#undef CASE_OP
}

InterpretResult interpretAST(VM* pvm, StmtList* statements) {
  // Type checking (matches the CLI pipeline in main.c runFile, which
  // checks before calling here; embedders via proxpl_api previously
  // skipped checking entirely). On failure the program is refused
  // with INTERPRET_COMPILE_ERROR, same as parse/generate failures.
  // The checker allocates only its own symbol tables (no GC objects),
  // so it is safe before the GC-disable below. CLI runs therefore
  // check twice (main.c, then here) -- a pure AST walk, and it keeps
  // one enforcement point for every entry path.
  {
      TypeChecker checker;
      initTypeChecker(&checker);
      bool typesOk = checkTypes(&checker, statements);
      int typeErrors = checker.errorCount;
      freeTypeChecker(&checker);
      if (!typesOk) {
          fprintf(stderr, "[Type Error] Type checking failed with %d error(s); refusing to execute.\n",
                  typeErrors);
          return INTERPRET_COMPILE_ERROR;
      }
  }

  // Disable GC during compilation to prevent freeing unrooted function/constants
  size_t oldNextGC = pvm->nextGC;
  pvm->nextGC = (size_t)-1; // SIZE_MAX

  ObjFunction* function = newFunction();
  
  // Connect the AST-based bytecode generator
  if (!generateBytecode(statements, function)) {
      pvm->nextGC = oldNextGC;
      return INTERPRET_COMPILE_ERROR;
  }
  
  if (!verifyFunction(function, "interpretAST")) {
      pvm->nextGC = oldNextGC;
      return INTERPRET_COMPILE_ERROR;
  }

  // printf("DEBUG: Generated bytecode. Function: %p\n", function);
  if (function->chunk.code == NULL) {
      fprintf(stderr, "Fatal Error: Bytecode generation produced NULL chunk code.\n");
      pvm->nextGC = oldNextGC;
      return INTERPRET_COMPILE_ERROR;
  } else {
      // printf("DEBUG: Chunk code size: %d\n", function->chunk.count);
  }

  
  // Setup for execution
  push(pvm, OBJ_VAL(function));
  ObjClosure* closure = newClosure(function);
  pop(pvm);
  push(pvm, OBJ_VAL(closure));
  
  // Restore GC
  pvm->nextGC = oldNextGC;
  
  CallFrame* frame = &pvm->frames[pvm->frameCount++];
  frame->closure = closure;
  frame->ip = function->chunk.code;
  frame->slots = pvm->stack;

  // printf("DEBUG: Starting execution...\n");
  InterpretResult result = runEx(pvm, 0);
  // printf("DEBUG: Execution finished with result: %d\n", result);

  return result;
}

InterpretResult interpret(VM* pvm, const char* source) {
  pvm->source = source;
  ObjFunction* function = compile(source);
  if (function == NULL) return INTERPRET_COMPILE_ERROR;

  if (!verifyFunction(function, "interpret")) {
      return INTERPRET_COMPILE_ERROR;
  }

  push(pvm, OBJ_VAL(function));
  ObjClosure* closure = newClosure(function);
  pop(pvm);
  push(pvm, OBJ_VAL(closure));

  CallFrame* frame = &pvm->frames[pvm->frameCount++];
  frame->closure = closure;
  frame->ip = function->chunk.code;
  frame->slots = pvm->stack;

  InterpretResult result = runEx(pvm, 0);

  return result;
}

void defineNative(VM* pvm, const char* name, NativeFn function) {
  push(pvm, OBJ_VAL(copyString(name, (int)strlen(name))));
  push(pvm, OBJ_VAL(newNative(function)));
  tableSet(&pvm->globals, AS_STRING(pvm->stackTop[-2]), pvm->stackTop[-1]);
  pop(pvm);
  pop(pvm);
}

InterpretResult interpretChunk(VM* pvm, Chunk* chunk) {
    // Raw chunks may come from untrusted .pxbc files: never execute
    // unverified bytecode (see src/vm/verifier.c).
    if (!verifyChunk(chunk, "interpretChunk")) {
        return INTERPRET_COMPILE_ERROR;
    }

    // Wrap the raw chunk into a function/closure
    ObjFunction* function = newFunction();
    function->chunk = *chunk; 
    
    // NOTE: This assumes ownership transfer or temporary usage.
    // Ensure we don't double free if main.c owns chunk.
    // For REPL, main.c inits chunk. function->chunk is a shallow copy.
    // function destructor will try to free chunk.
    // We should zero out function->chunk before returning or accept double-free risk?
    // Proper fix: `interpretChunk` should take compiled function, not chunk.
    // But to unblock REPL:
    
    push(pvm, OBJ_VAL(function));
    ObjClosure* closure = newClosure(function);
    pop(pvm);
    push(pvm, OBJ_VAL(closure));
    
    CallFrame* frame = &pvm->frames[pvm->frameCount++];
    frame->closure = closure;
    frame->ip = function->chunk.code;
    frame->slots = pvm->stack;
    
    // Disable GC during raw chunk execution to prevent freeing transient objects
    size_t oldNextGC = pvm->nextGC;
    pvm->nextGC = (size_t)-1;
    
    InterpretResult result = runEx(pvm, 0);
    
    // Restore GC
    pvm->nextGC = oldNextGC;
    
    // CRITICAL: Prevent double-free of chunk code/constants.
    // The ObjFunction 'function' now points to the same memory as the input 'chunk'.
    // When 'function' is eventually GC'd, it would try to free this memory.
    // By zeroing it out here, we ensure 'function' doesn't own the buffers.
    // This is safe because 'run' has finished and the closure/function are 
    // about to be unreachable or are owned by the caller's stack management.
    initChunk(&function->chunk);
    
    return result;
}

