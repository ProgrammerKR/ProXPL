// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

#ifndef PROX_VM_H
#define PROX_VM_H

#include "common.h"
#include "value.h"
#include "table.h" 
#include "importer.h"
#include <setjmp.h>

#define FRAMES_MAX 1024
#define STACK_MAX (FRAMES_MAX * 256)

/* Global Inline Cache Entry:
 * Storing the table's entries pointer allows us to detect rehashes.
 * If vm->globals.entries == cache->entries, then cache->entry is valid. */
typedef struct {
    Entry* entries; 
    Entry* entry;
} GICEntry;

// CallFrame is now defined in common.h

struct VM {
  CallFrame frames[FRAMES_MAX];
  int frameCount;

  Value stack[STACK_MAX];
  Value* stackTop;
  Table globals;
  Table strings;
  Obj* objects;
  struct ObjUpvalue* openUpvalues;
  
  // GC State
  int grayCount;
  int grayCapacity;
  Obj** grayStack;
  size_t bytesAllocated;
  size_t nextGC;
  bool gcInProgress; // collectGarbage re-entrancy guard (per-VM, issue #39)

  const char* source;
  
  // Track all allocated source files for proper cleanup
  char** sourceFiles;
  int sourceCount;
  int sourceCapacity;

  Importer importer;
  struct ObjList* cliArgs;
  struct ObjString* initString;

  // COP State
  ObjContext* activeContextStack[64];
  int activeContextCount;
  
  // Exception handling
  jmp_buf exceptionJump;
  bool hasExceptionJump;
  bool hadRuntimeError;
  
  // Observability / Metrics
  struct {
      size_t instructionsExecuted;
      size_t functionCalls;
      size_t peakMemory;
      size_t gcCycles;
      double totalGCPause;
      bool profileMode;
  } metrics;
};

typedef enum {
  INTERPRET_OK,
  INTERPRET_COMPILE_ERROR,
  INTERPRET_RUNTIME_ERROR
} InterpretResult;

extern PROX_API VM vm;

void initVM(VM* vm);
void freeVM(VM* vm);
void trackSource(VM* vm, char* source);
InterpretResult interpret(VM* vm, const char* source);
InterpretResult interpretChunk(VM* vm, Chunk* chunk);
InterpretResult interpretAST(VM* vm, StmtList* statements);
/* Bytecode verifier (src/vm/verifier.c): validates a chunk/function
   before execution. Returns false and prints a diagnostic on failure. */
bool verifyChunk(Chunk* chunk, const char* sourceName);
bool verifyFunction(ObjFunction* function, const char* sourceName);
void push(VM* vm, Value value);
Value pop(VM* vm);
Value peek(VM* vm, int distance);
bool isFalsey(Value value);
void defineNative(VM* vm, const char* name, NativeFn function);
bool bindMethod(struct ObjClass *klass, struct ObjString *name, VM *vm);
void defineMethod(struct ObjString *name, VM *vm);
void closeUpvalues(VM *vm, Value *last);
struct ObjUpvalue *captureUpvalue(Value *local, VM *vm);
bool invokeFromClass(struct ObjClass *klass, struct ObjString *name, int argCount, VM *vm);
bool invoke(struct ObjString *name, int argCount, VM *vm);
bool callValue(Value callee, int argCount, VM *vm);
// Synchronous actor message dispatch for OP_ACTOR_SEND /
// OP_ACTOR_REQUEST. Stack on entry: [receiver, message].
// Returns false (after runtimeError) when no handler matches.
bool actorDispatch(VM *vm, bool isRequest);
void runtimeError(VM* vm, const char* format, ...);

#endif // PROX_VM_H
