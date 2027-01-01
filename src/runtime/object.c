// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/memory.h"
#include "../include/object.h"
#include "../include/value.h"
#include "../include/vm.h"
#include "../include/bytecode.h" 

// This is the critical fix for the "vm undeclared" error:
extern VM vm; 

#define ALLOCATE_OBJ(type, objectType) \
  (type *)allocateObject(sizeof(type), objectType)

static Obj *allocateObject(size_t size, ObjType type) {
  // Ownership (issue #39): convenience constructors link objects
  // into the global VM's list; see gc.h for the full rules.
  Obj *object = (Obj *)reallocate(&vm, NULL, 0, size);
  object->type = type;
  object->isMarked = false; // Initialize to prevent garbage values
  object->next = vm.objects;
  vm.objects = object;
  return object;
}

ObjFunction *newFunction(void) {
  ObjFunction *function = ALLOCATE_OBJ(ObjFunction, OBJ_FUNCTION);
  function->arity = 0;
  function->upvalueCount = 0;
  function->name = NULL;
  function->access = ACCESS_PUBLIC;
  function->isStatic = false;
  function->isAbstract = false;
  function->ownerClass = NULL;
  function->cache = NULL;
  initChunk(&function->chunk); // Requires chunk.h
  return function;
}

ObjNative *newNative(NativeFn function) {
  ObjNative *native = ALLOCATE_OBJ(ObjNative, OBJ_NATIVE);
  native->function = function;
  return native;
}

ObjForeign *newForeign(ObjString* name, void* library, void* function, void (*finalizer)(void*)) {
  ObjForeign *foreign = ALLOCATE_OBJ(ObjForeign, OBJ_FOREIGN);
  foreign->name = name;
  foreign->library = library;
  foreign->function = function;
  // `function` (callable target, e.g. FFI) and `finalizer`
  // (payload destructor run by the GC on collection/shutdown)
  // are independent slots. They were previously conflated:
  // the destructor was stored as the callable and `finalizer`
  // forced to NULL, so net/builder payloads were never freed.
  foreign->finalizer = finalizer;
  return foreign;
}

ObjModule *newModule(ObjString *name) {
  ObjModule *module = ALLOCATE_OBJ(ObjModule, OBJ_MODULE);
  module->name = name;
  initTable(&module->exports);
  return module;
}

static ObjString *allocateString(char *chars, int length, uint32_t hash) {
  ObjString *string = (ObjString *)allocateObject(sizeof(ObjString) + length + 1, OBJ_STRING);
  string->length = length;
  string->hash = hash;
  memcpy(string->chars, chars, length);
  string->chars[length] = '\0';
  
  // Intern the string. Protect from GC during tableSet with a
  // stack push -- but at a FULL stack push() would overflow into
  // runtimeError (whose own string copy would recurse here).
  // Guarantee the slot by temporarily dropping the top value.
  bool droppedTop = false;
  if (vm.stackTop >= vm.stack + STACK_MAX) {
      vm.stackTop--;
      droppedTop = true;
  }
  push(&vm, OBJ_VAL(string));
  tableSet(&vm.strings, string, NIL_VAL);
  pop(&vm);
  if (droppedTop) {
      vm.stackTop++;
  }
  
  return string;
}

static uint32_t hashString(const char *key, int length) {
  uint32_t hash = 2166136261u;
  for (int i = 0; i < length; i++) {
    hash ^= (uint8_t)key[i];
    hash *= 16777619;
  }
  return hash;
}

ObjString *takeString(char *chars, int length) {
  uint32_t hash = hashString(chars, length);
  
  ObjString *interned = tableFindString(&vm.strings, chars, length, hash);
  if (interned != NULL) {
      FREE_ARRAY(&vm, char, chars, length + 1);
      return interned;
  }

  // With Flexible Array Member, we cannot "take" the pointer. We must copy.
  // allocateString copies 'chars', so we must free the original 'chars' now.
  ObjString* string = allocateString(chars, length, hash);
  FREE_ARRAY(&vm, char, chars, length + 1);
  return string;
}

ObjString *copyString(const char *chars, int length) {
  uint32_t hash = hashString(chars, length);
  
  // Check if string is already interned
  ObjString *interned = tableFindString(&vm.strings, chars, length, hash);
  if (interned != NULL) return interned;

  return allocateString((char*)chars, length, hash);
}

void printObject(Value value) {
  switch (OBJ_TYPE(value)) {
  case OBJ_STRING:
    printf("%s", AS_CSTRING(value));
    break;
  case OBJ_FUNCTION: {
    ObjFunction *function = (ObjFunction *)AS_OBJ(value);
    if (function->name == NULL) {
      printf("<script>");
      return;
    }
    printf("<fn %s>", function->name->chars);
    break;
  }
  case OBJ_NATIVE:
    printf("<native fn>");
    break;
  case OBJ_MODULE: {
    ObjModule *mod = (ObjModule*)AS_OBJ(value);
    printf("<module %s>", mod->name ? mod->name->chars : "unknown");
    break;
  }
  case OBJ_CLOSURE: {
    ObjClosure *cl = (ObjClosure*)AS_OBJ(value);
    if (cl->function) printObject(OBJ_VAL(cl->function));
    else printf("<closure>");
    break;
  }
  case OBJ_UPVALUE:
    printf("upvalue");
    break;
  case OBJ_CLASS: {
    struct ObjClass *klass = (struct ObjClass*)AS_OBJ(value);
    printf("<class %s>", klass->name ? klass->name->chars : "anonymous");
    break;
  }
  case OBJ_INTERFACE: {
    ObjInterface *iface = (ObjInterface*)AS_OBJ(value);
    printf("<interface %s>", iface->name ? iface->name->chars : "anonymous");
    break;
  }
  case OBJ_INSTANCE: {
    struct ObjInstance *inst = (struct ObjInstance*)AS_OBJ(value);
    printf("<instance %s>", (inst->klass && inst->klass->name) ? inst->klass->name->chars : "anonymous");
    break;
  }
  case OBJ_BOUND_METHOD: {
    struct ObjBoundMethod *bm = (struct ObjBoundMethod*)AS_OBJ(value);
    if (bm->method && bm->method->function) printObject(OBJ_VAL(bm->method->function));
    else printf("<bound method>");
    break;
  }
  case OBJ_FOREIGN: {
    ObjForeign *f = (ObjForeign*)AS_OBJ(value);
    printf("<foreign fn %s>", f->name ? f->name->chars : "unknown");
    break;
  }
  case OBJ_LIST:
    printf("[list]");
    break;
  case OBJ_DICTIONARY:
    printf("{dictionary}");
    break;
  case OBJ_TASK:
    printf("<task>");
    break;
  case OBJ_TENSOR: {
      ObjTensor *t = (ObjTensor*)AS_OBJ(value);
      if (t->dimCount <= 0 || t->dims == NULL) {
          printf("<tensor empty>");
      } else {
          printf("<tensor %d", t->dims[0]);
          for (int i = 1; i < t->dimCount; i++) printf("x%d", t->dims[i]);
          printf(">");
      }
      break;
  }
  case OBJ_CONTEXT: {
    ObjContext *ctx = AS_CONTEXT(value);
    printf("<context %s>", ctx->name ? ctx->name->chars : "anonymous");
    break;
  }
  case OBJ_LAYER: {
    ObjLayer *layer = AS_LAYER(value);
    printf("<layer %s>", layer->name ? layer->name->chars : "anonymous");
    break;
  }
  case OBJ_INTENT: {
    ObjIntent *intent = AS_INTENT(value);
    printf("<intent %s>", intent->name ? intent->name->chars : "anonymous");
    break;
  }
  case OBJ_RESOLVER: {
    ObjResolver *res = AS_RESOLVER(value);
    printf("<resolver %s>", res->name ? res->name->chars : "anonymous");
    break;
  }
  case OBJ_ACTOR: {
    ObjActor *actor = AS_ACTOR(value);
    printf("<actor %s>", actor->name ? actor->name->chars : "anonymous");
    break;
  }
  case OBJ_CHANNEL:
    printf("<channel>");
    break;
  }
}

struct ObjTask *newTask(void* hdl, ResumeFn resume) {
  ObjTask *task = (ObjTask *)allocateObject(sizeof(ObjTask), OBJ_TASK);
  task->coroHandle = hdl;
  task->resume = resume;
  task->completed = false;
  task->result = NULL_VAL;
  task->next = NULL;
  return task;
}

ObjClosure *newClosure(ObjFunction *function) {
  ObjClosure *closure = ALLOCATE_OBJ(ObjClosure, OBJ_CLOSURE);
  closure->function = function;
  closure->upvalues = NULL;
  closure->upvalueCount = 0;
  
  if (function->upvalueCount > 0) {
    // Protect closure from GC during array allocation
    extern VM vm;
    push(&vm, OBJ_VAL(closure));

    ObjUpvalue **upvalues = ALLOCATE(&vm, ObjUpvalue*, function->upvalueCount);
    for (int i = 0; i < function->upvalueCount; i++) {
      upvalues[i] = NULL;
    }
    
    closure->upvalues = upvalues;
    closure->upvalueCount = function->upvalueCount;
    pop(&vm); // Unprotect
  }

  return closure;
}

ObjUpvalue *newUpvalue(Value *slot) {
  ObjUpvalue *upvalue = ALLOCATE_OBJ(ObjUpvalue, OBJ_UPVALUE);
  upvalue->closed = NIL_VAL;
  upvalue->location = slot;
  upvalue->next = NULL;
  return upvalue;
}

struct ObjClass *newClass(ObjString *name) {
  struct ObjClass *klass = ALLOCATE_OBJ(struct ObjClass, OBJ_CLASS);
  klass->name = name;
  initTable(&klass->methods);
  klass->interfaceCount = 0;
  klass->interfaces = NULL;
  return klass;
}

struct ObjInterface *newInterface(ObjString *name) {
  struct ObjInterface *interface = ALLOCATE_OBJ(struct ObjInterface, OBJ_INTERFACE);
  interface->name = name;
  initTable(&interface->methods);
  return interface;
}

struct ObjInstance *newInstance(struct ObjClass *klass) {
  struct ObjInstance *instance = ALLOCATE_OBJ(struct ObjInstance, OBJ_INSTANCE);
  instance->klass = klass;
  initTable(&instance->fields);
  return instance;
}

struct ObjBoundMethod *newBoundMethod(Value receiver, ObjClosure *method) {
  struct ObjBoundMethod *bound = ALLOCATE_OBJ(struct ObjBoundMethod, OBJ_BOUND_METHOD);
  bound->receiver = receiver;
  bound->method = method;
  return bound;
}

struct ObjList *newList(void) {
  struct ObjList *list = ALLOCATE_OBJ(struct ObjList, OBJ_LIST);
  list->count = 0;
  list->capacity = 0;
  list->items = NULL;
  return list;
}

struct ObjDictionary *newDictionary(void) {
  struct ObjDictionary *dict = ALLOCATE_OBJ(struct ObjDictionary, OBJ_DICTIONARY);
  initTable(&dict->items);
  return dict;
}

ObjTensor *newTensor(int dimCount, int *dims, double *data) {
    if (dimCount < 0) dimCount = 0;
    ObjTensor *tensor = ALLOCATE_OBJ(ObjTensor, OBJ_TENSOR);
    tensor->dimCount = dimCount;
    tensor->dims = NULL;
    tensor->size = 0;
    tensor->data = NULL;

    push(&vm, OBJ_VAL(tensor));

    if (dimCount > 0 && dims != NULL) {
        tensor->dims = ALLOCATE(&vm, int, dimCount);
        memcpy(tensor->dims, dims, sizeof(int) * (size_t)dimCount);

        long long total = 1;
        for (int i = 0; i < dimCount; i++) {
            int d = dims[i] < 0 ? 0 : dims[i];
            if (d == 0) {
                total = 0;
                break;
            }
            if (total > 100000000LL / d) {
                total = 100000000LL;
                break;
            }
            total *= d;
        }
        tensor->size = (int)total;

        if (tensor->size > 0) {
            tensor->data = ALLOCATE(&vm, double, tensor->size);
            if (data != NULL) {
                memcpy(tensor->data, data, sizeof(double) * (size_t)tensor->size);
            } else {
                memset(tensor->data, 0, sizeof(double) * (size_t)tensor->size);
            }
        }
    }

    pop(&vm);
    return tensor;
}

ObjContext *newContext(ObjString *name) {
  ObjContext *context = ALLOCATE_OBJ(ObjContext, OBJ_CONTEXT);
  context->name = name;
  initTable(&context->layers);
  return context;
}

ObjLayer *newLayer(ObjString *name) {
  ObjLayer *layer = ALLOCATE_OBJ(ObjLayer, OBJ_LAYER);
  layer->name = name;
  initTable(&layer->methods);
  return layer;
}

ObjIntent *newIntent(ObjString *name, int paramCount) {
  ObjIntent *intent = ALLOCATE_OBJ(ObjIntent, OBJ_INTENT);
  intent->name = name;
  intent->paramCount = paramCount;
  intent->resolvers = NULL;
  intent->resolverCount = 0;
  intent->resolverCapacity = 0;
  return intent;
}

void intentAddResolver(ObjIntent* intent, ObjResolver* resolver) {
  if (intent->resolverCapacity < intent->resolverCount + 1) {
    int oldCapacity = intent->resolverCapacity;
    intent->resolverCapacity = GROW_CAPACITY(oldCapacity);
    push(&vm, OBJ_VAL(intent));
    push(&vm, OBJ_VAL(resolver));
    intent->resolvers = GROW_ARRAY(&vm, ObjResolver*, intent->resolvers, oldCapacity, intent->resolverCapacity);
    pop(&vm);
    pop(&vm);
  }
  intent->resolvers[intent->resolverCount++] = resolver;
}

ObjResolver *newResolver(ObjString *name, int targetIntentId, ObjClosure *handler, ResolverPattern *patterns, int patternCount) {
  ObjResolver *resolver = ALLOCATE_OBJ(ObjResolver, OBJ_RESOLVER);
  resolver->name = name;
  resolver->targetIntentId = targetIntentId;
  resolver->handler = handler;
  resolver->patterns = patterns;
  resolver->patternCount = patternCount;
  return resolver;
}

ObjActor *newActor(ObjString *name) {
  ObjActor *actor = ALLOCATE_OBJ(ObjActor, OBJ_ACTOR);
  actor->name = name;
  initTable(&actor->fields);
  actor->mailboxHead = NULL;
  actor->mailboxTail = NULL;
  actor->mailboxCount = 0;
  actor->isProcessing = false;
  actor->supervisor = NULL;
  return actor;
}

ObjChannel *newChannel(int capacity) {
  if (capacity < 0) capacity = 0;
  ObjChannel *channel = ALLOCATE_OBJ(ObjChannel, OBJ_CHANNEL);
  channel->capacity = capacity;
  channel->count = 0;
  channel->buffer = NULL;
  channel->head = 0;
  channel->tail = 0;
  channel->isClosed = false;
  channel->waitingReceivers = NULL;
  channel->waitingSenders = NULL;
  if (capacity > 0) {
      push(&vm, OBJ_VAL(channel));
      channel->buffer = ALLOCATE(&vm, Value, capacity);
      for (int i = 0; i < capacity; i++) channel->buffer[i] = NULL_VAL;
      pop(&vm);
  }
  return channel;
}
