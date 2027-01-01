// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

#ifndef PROX_OBJECT_H
#define PROX_OBJECT_H

#include "common.h"
#include "value.h"
#include "bytecode.h" 
#include "table.h" 

#define OBJ_TYPE(value) (AS_OBJ(value)->type)

#define IS_STRING(value) isObjType(value, OBJ_STRING)
#define AS_STRING(value) ((ObjString *)AS_OBJ(value))
#define AS_CSTRING(value) (((ObjString *)AS_OBJ(value))->chars)

// Macros for Functions
#define IS_FUNCTION(value) isObjType(value, OBJ_FUNCTION)
#define AS_FUNCTION(value) ((ObjFunction *)AS_OBJ(value))

// Macros for Native Functions
#define IS_NATIVE(value) isObjType(value, OBJ_NATIVE)
#define AS_NATIVE(value) (((ObjNative *)AS_OBJ(value))->function)

// Macros for Modules
#define IS_MODULE(value) isObjType(value, OBJ_MODULE)
#define AS_MODULE(value) ((ObjModule *)AS_OBJ(value))

#define IS_UPVALUE(value) isObjType(value, OBJ_UPVALUE)
#define AS_UPVALUE(value) ((ObjUpvalue *)AS_OBJ(value))

#define IS_CLOSURE(value) isObjType(value, OBJ_CLOSURE)
#define AS_CLOSURE(value) ((ObjClosure *)AS_OBJ(value))

#define IS_CLASS(value) isObjType(value, OBJ_CLASS)
#define AS_CLASS(value) ((struct ObjClass *)AS_OBJ(value))

#define IS_INSTANCE(value) isObjType(value, OBJ_INSTANCE)
#define AS_INSTANCE(value) ((struct ObjInstance *)AS_OBJ(value))

#define IS_BOUND_METHOD(value) isObjType(value, OBJ_BOUND_METHOD)
#define AS_BOUND_METHOD(value) ((struct ObjBoundMethod *)AS_OBJ(value))

#define IS_TASK(value) isObjType(value, OBJ_TASK)
#define AS_TASK(value) ((struct ObjTask *)AS_OBJ(value))

#define IS_LIST(value) isObjType(value, OBJ_LIST)
#define AS_LIST(value) ((struct ObjList *)AS_OBJ(value))

#define IS_DICTIONARY(value) isObjType(value, OBJ_DICTIONARY)
#define AS_DICTIONARY(value) ((struct ObjDictionary *)AS_OBJ(value))

#define IS_INTERFACE(value) isObjType(value, OBJ_INTERFACE)
#define AS_INTERFACE(value) ((ObjInterface *)AS_OBJ(value))

#define IS_FOREIGN(value) isObjType(value, OBJ_FOREIGN)
#define AS_FOREIGN(value) ((ObjForeign *)AS_OBJ(value))

#define IS_INTENT(value) isObjType(value, OBJ_INTENT)
#define AS_INTENT(value) ((ObjIntent *)AS_OBJ(value))

#define IS_RESOLVER(value) isObjType(value, OBJ_RESOLVER)
#define AS_RESOLVER(value) ((ObjResolver *)AS_OBJ(value))

#define IS_CONTEXT(value) isObjType(value, OBJ_CONTEXT)
#define AS_CONTEXT(value) ((ObjContext *)AS_OBJ(value))

#define IS_LAYER(value) isObjType(value, OBJ_LAYER)
#define AS_LAYER(value) ((ObjLayer *)AS_OBJ(value))

#define IS_ACTOR(value) isObjType(value, OBJ_ACTOR)
#define AS_ACTOR(value) ((ObjActor *)AS_OBJ(value))

#define IS_CHANNEL(value) isObjType(value, OBJ_CHANNEL)
#define AS_CHANNEL(value) ((ObjChannel *)AS_OBJ(value))

typedef enum {
  OBJ_STRING,
  OBJ_FUNCTION,
  OBJ_NATIVE,
  OBJ_MODULE,
  OBJ_UPVALUE,
  OBJ_CLOSURE,
  OBJ_CLASS,
  OBJ_INSTANCE,
  OBJ_BOUND_METHOD,
  OBJ_LIST,
  OBJ_DICTIONARY,
  OBJ_FOREIGN,

  OBJ_TASK,
  OBJ_INTERFACE,
  OBJ_TENSOR,
  OBJ_CONTEXT,
  OBJ_LAYER,
  OBJ_INTENT,
  OBJ_RESOLVER,
  
  OBJ_ACTOR,
  OBJ_CHANNEL
} ObjType;

struct Obj {
  ObjType type;
  bool isMarked;
  struct Obj *next;
};

struct ObjString {
  Obj obj;
  int length;
  uint32_t hash;
  char chars[];
};

struct ObjFunction {
  Obj obj;
  int arity;
  int upvalueCount;
  Chunk chunk;
  ObjString *name;
  AccessLevel access;
  bool isStatic;
  bool isAbstract;
  struct ObjClass *ownerClass;
  void* cache;
};


// NativeFn moved to common.h

struct ObjNative {
  Obj obj;
  NativeFn function;
};

struct ObjModule {
  Obj obj;
  ObjString *name;
  Table exports; // Symbols exported by this module
};

typedef struct ObjUpvalue {
  Obj obj;
  Value *location;
  Value closed;
  struct ObjUpvalue *next;
} ObjUpvalue;

typedef struct ObjClosure {
  Obj obj;
  ObjFunction *function;
  ObjUpvalue **upvalues;
  int upvalueCount;
} ObjClosure;

// Interfaces are essentially named method tables?
// Or just type markers? For now, simple marker with name.
typedef struct ObjInterface {
  Obj obj;
  ObjString *name;
  Table methods; 
} ObjInterface;

struct ObjClass {
  Obj obj;
  ObjString *name;
  Table methods;
  int interfaceCount;
  Value *interfaces; 
};

struct ObjInstance {
  Obj obj;
  struct ObjClass *klass; // 'class' is a keyword in C++
  Table fields;
};

struct ObjBoundMethod {
  Obj obj;
  Value receiver;
  ObjClosure *method;
};

struct ObjList {
  Obj obj;
  int count;
  int capacity;
  Value *items;
};

struct ObjDictionary {
  Obj obj;
  Table items;
};

typedef struct ObjForeign {
  Obj obj;
  ObjString* name;
  void* library; // dlopen/LoadLibrary handle or native resource pointer
  void* function; // dlsym/GetProcAddress pointer
  void (*finalizer)(void*); // Optional destructor for native resources
} ObjForeign;

typedef struct ObjTask ObjTask;

typedef void (*ResumeFn)(void*);

struct ObjTask {
  Obj obj;
  void* coroHandle; // LLVM Coroutine Handle
  ResumeFn resume;  // Helper to resume coroutine
  bool completed;
  Value result;
  struct ObjTask* next; // For scheduler queue
};

#define IS_CONTEXT(value) isObjType(value, OBJ_CONTEXT)
#define AS_CONTEXT(value) ((ObjContext *)AS_OBJ(value))

#define IS_LAYER(value) isObjType(value, OBJ_LAYER)
#define AS_LAYER(value) ((ObjLayer *)AS_OBJ(value))

struct ObjLayer {
  Obj obj;
  ObjString *name;
  Table methods; // Map of name -> closure
};

struct ObjContext {
  Obj obj;
  ObjString *name;
  Table layers; // Map of name -> ObjLayer
};

typedef struct ObjTensor {
  Obj obj;
  int dimCount;
  int *dims;
  int size; // Total number of elements
  double *data; 
} ObjTensor;

#define IS_TENSOR(value) isObjType(value, OBJ_TENSOR)
#define AS_TENSOR(value) ((ObjTensor *)AS_OBJ(value))

typedef struct {
  Obj obj;
  ObjString *name;
  int paramCount;
  struct ObjResolver **resolvers;
  int resolverCount;
  int resolverCapacity;
} ObjIntent;

// One position of a resolver pattern: either a binder (the
// argument binds to a handler local of that name; codegen
// declares those) or a literal matched by value at dispatch.
typedef struct {
  Value literal;
  bool isBinder;
} ResolverPattern;

typedef struct ObjResolver {
  Obj obj;
  ObjString *name;
  int targetIntentId;
  ObjClosure *handler;
  ResolverPattern *patterns;
  int patternCount;
} ObjResolver;

typedef struct ObjMessage {
  Value payload;
  Value sender;
  struct ObjMessage *next;
} ObjMessage;

typedef struct ObjActor {
  Obj obj;
  ObjString *name;
  Table fields;
  ObjMessage *mailboxHead;
  ObjMessage *mailboxTail;
  int mailboxCount;
  bool isProcessing;
  void *supervisor; 
} ObjActor;

typedef struct ObjChannel {
  Obj obj;
  int capacity;
  int count;
  Value *buffer;
  int head;
  int tail;
  bool isClosed;
  struct ObjTask *waitingReceivers;
  struct ObjTask *waitingSenders;
} ObjChannel;

#ifdef __cplusplus
extern "C" {
#endif

ObjString *takeString(char *chars, int length);
ObjString *copyString(const char *chars, int length);
ObjFunction *newFunction(void);
ObjNative *newNative(NativeFn function);

ObjModule *newModule(ObjString *name);
ObjClosure *newClosure(ObjFunction *function);
ObjUpvalue *newUpvalue(Value *slot);
struct ObjClass *newClass(ObjString *name);
struct ObjInterface *newInterface(ObjString *name);
struct ObjInstance *newInstance(struct ObjClass *klass);
struct ObjBoundMethod *newBoundMethod(Value receiver, ObjClosure *method);

ObjIntent *newIntent(ObjString *name, int paramCount);
void intentAddResolver(ObjIntent* intent, ObjResolver* resolver);
ObjResolver *newResolver(ObjString *name, int targetIntentId, ObjClosure *handler, ResolverPattern *patterns, int patternCount);
struct ObjList *newList(void);
struct ObjDictionary *newDictionary(void);
// Foreign handle: `library` is the opaque payload, `function`
// an optional callable C target (FFI), and `finalizer` an
// optional payload destructor the GC runs on collection/shutdown.
ObjForeign *newForeign(ObjString* name, void* library, void* function, void (*finalizer)(void*));
struct ObjTask *newTask(void* hdl, ResumeFn resume);
ObjTensor *newTensor(int dimCount, int *dims, double *data);
ObjContext *newContext(ObjString *name);
ObjLayer *newLayer(ObjString *name);

ObjActor *newActor(ObjString *name);
ObjChannel *newChannel(int capacity);

void printObject(Value value);
void appendToList(struct ObjList* list, Value value);

static inline bool isObjType(Value value, ObjType type) {
  return IS_OBJ(value) && AS_OBJ(value)->type == type;
}

#ifdef __cplusplus
}
#endif

#endif // PROX_OBJECT_H
