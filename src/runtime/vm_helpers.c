// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

#include <stdio.h>
#include <string.h>
#include <stdarg.h>

#include "../include/common.h"
#include "../include/vm.h"
#include "../include/object.h"
#include "../include/memory.h"
#include "../include/debug.h"
#include "../include/compiler.h"


void closeUpvalues(VM *pVM, Value *last) {
  while (pVM->openUpvalues != NULL &&
         pVM->openUpvalues->location >= last) {
    ObjUpvalue *upvalue = pVM->openUpvalues;
    upvalue->closed = *upvalue->location;
    upvalue->location = &upvalue->closed;
    pVM->openUpvalues = upvalue->next;
  }
}

ObjUpvalue *captureUpvalue(Value *local, VM *pVM) {
  ObjUpvalue *prevUpvalue = NULL;
  ObjUpvalue *upvalue = pVM->openUpvalues;
  while (upvalue != NULL && upvalue->location > local) {
    prevUpvalue = upvalue;
    upvalue = upvalue->next;
  }

  if (upvalue != NULL && upvalue->location == local) {
    return upvalue;
  }

  ObjUpvalue *createdUpvalue = newUpvalue(local);
  createdUpvalue->next = upvalue;

  if (prevUpvalue == NULL) {
    pVM->openUpvalues = createdUpvalue;
  } else {
    prevUpvalue->next = createdUpvalue;
  }

  return createdUpvalue;
}

void defineMethod(ObjString *name, VM *pVM) {
  Value method = peek(pVM, 0);
  Value target = peek(pVM, 1);
  if (IS_CLASS(target)) {
    ObjClass *klass = AS_CLASS(target);
    if (IS_CLOSURE(method)) {
      AS_CLOSURE(method)->function->ownerClass = klass;
    }
    tableSet(&klass->methods, name, method);
  } else if (IS_INTERFACE(target)) {
    ObjInterface *iface = AS_INTERFACE(target);
    tableSet(&iface->methods, name, method);
  } else if (IS_LAYER(target)) {
    ObjLayer *layer = AS_LAYER(target);
    tableSet(&layer->methods, name, method);
  } else {
    runtimeError(pVM, "Invalid target for method definition.");
    return;
  }
  pop(pVM);
}

bool bindMethod(struct ObjClass *klass, ObjString *name, VM *pVM) {
  Value method;
  if (!tableGet(&klass->methods, name, &method)) {
    runtimeError(pVM, "Undefined property '%s'.", name->chars);
    return false;
  }

  if (IS_CLOSURE(method)) {
    ObjBoundMethod *bound = newBoundMethod(peek(pVM, 0), AS_CLOSURE(method));
    pop(pVM);
    push(pVM, OBJ_VAL(bound));
  } else {
    pop(pVM);
    push(pVM, method);
  }
  return true;
}

bool call(ObjClosure *closure, int argCount, VM *pVM) {
  if (argCount != closure->function->arity) {
    runtimeError(pVM, "Expected %d arguments but got %d.",
                 closure->function->arity, argCount);
    return false;
  }

  if (pVM->frameCount == FRAMES_MAX) {
    runtimeError(pVM, "Stack overflow.");
    return false;
  }

  if (pVM->metrics.profileMode) pVM->metrics.functionCalls++;

  CallFrame *frame = &pVM->frames[pVM->frameCount++];
  frame->closure = closure;
  frame->ip = closure->function->chunk.code;
  frame->slots = pVM->stackTop - argCount - 1;
  return true;
}

bool callValue(Value callee, int argCount, VM *pVM) {
  if (IS_OBJ(callee)) {
    switch (OBJ_TYPE(callee)) {
    case OBJ_BOUND_METHOD: {
      ObjBoundMethod *bound = AS_BOUND_METHOD(callee);
      pVM->stackTop[-argCount - 1] = bound->receiver;
      return call(bound->method, argCount, pVM);
    }
    case OBJ_CLASS: {
      ObjClass *klass = AS_CLASS(callee);
      pVM->stackTop[-argCount - 1] = OBJ_VAL(newInstance(klass));
      Value initializer;
      if (tableGet(&klass->methods, pVM->initString, &initializer)) {
        if (IS_CLOSURE(initializer)) {
          return call(AS_CLOSURE(initializer), argCount, pVM);
        }
        return callValue(initializer, argCount, pVM);
      } else if (argCount != 0) {
        runtimeError(pVM, "Expected 0 arguments but got %d.", argCount);
        return false;
      }
      return true;
    }
    case OBJ_CLOSURE:
      return call(AS_CLOSURE(callee), argCount, pVM);
    case OBJ_NATIVE: {
      NativeFn native = AS_NATIVE(callee);
      pVM->hadRuntimeError = false;
      Value result = native(argCount, pVM->stackTop - argCount);
      if (pVM->hadRuntimeError) return false;
      pVM->stackTop -= argCount + 1;
      push(pVM, result);
      return true;
    }
    default:
      break; // Non-callable object type
    }
  }
  runtimeError(pVM, "Can only call functions and classes.");
  return false;
}

bool invokeFromClass(struct ObjClass *klass, ObjString *name,
                            int argCount, VM *pVM) {
  Value method;
  if (!tableGet(&klass->methods, name, &method)) {
    runtimeError(pVM, "Undefined property '%s'.", name->chars);
    return false;
  }
  if (IS_CLOSURE(method)) {
    return call(AS_CLOSURE(method), argCount, pVM);
  }
  pVM->stackTop[-argCount - 1] = method;
  return callValue(method, argCount, pVM);
}

bool invoke(ObjString *name, int argCount, VM *pVM) {
  Value receiver = peek(pVM, argCount);

  if (IS_CLASS(receiver)) {
      return invokeFromClass(AS_CLASS(receiver), name, argCount, pVM);
  }

  if (!IS_INSTANCE(receiver)) {
    runtimeError(pVM, "Only instances and classes have methods.");
    return false;
  }

  struct ObjInstance *instance = AS_INSTANCE(receiver);

  Value value;
  if (tableGet(&instance->fields, name, &value)) {
    pVM->stackTop[-argCount - 1] = value;
    return callValue(value, argCount, pVM);
  }

  return invokeFromClass(instance->klass, name, argCount, pVM);
}

void appendToList(ObjList* list, Value value) {
    if (list->capacity < list->count + 1) {
        extern VM vm;
        bool rooted = (vm.stackTop != NULL && vm.stackTop >= vm.stack && (vm.stackTop + 2) <= (vm.stack + STACK_MAX));
        if (rooted) {
            push(&vm, OBJ_VAL(list));
            push(&vm, value);
        }
        int oldCapacity = list->capacity;
        list->capacity = GROW_CAPACITY(oldCapacity);
        list->items = GROW_ARRAY(&vm, Value, list->items, oldCapacity, list->capacity);
        if (rooted) {
            pop(&vm);
            pop(&vm);
        }
    }
    list->items[list->count++] = value;
}

// ------------------------------------------------------------------
// Actor messaging (OP_ACTOR_SEND / OP_ACTOR_REQUEST)
//
// Actors are ordinary instances whose class carries synthesized
// handler methods (see STMT_ACTOR_DECL codegen):
//   receive$<Tag>        named handler, 0 params (receive Tag {..})
//   receive$type:<Type>  typed handler, 1 param (receive(m: Type))
//   receive$*            catch-all handler, 1 param (receive(m))
//
// Dispatch is synchronous: the handler runs inline in the current
// call stack and its return value becomes the expression result
// (OP_ACTOR_REQUEST) or is discarded by the enclosing OP_POP
// (OP_ACTOR_SEND). There is no fiber/mailbox queue; `spawn` and
// supervised async delivery from the design docs are not built.
// ------------------------------------------------------------------

// Runtime type name of a payload, used to match typed generic
// handlers and to describe unhandled messages.
static const char* actorPayloadTypeName(Value v) {
  if (IS_NUMBER(v)) return "number";
  if (IS_BOOL(v)) return "bool";
  if (IS_OBJ(v)) {
    switch (OBJ_TYPE(v)) {
      case OBJ_STRING: return "string";
      case OBJ_INSTANCE: return AS_INSTANCE(v)->klass->name->chars;
      case OBJ_CLASS: return "class";
      case OBJ_LIST: return "list";
      case OBJ_DICTIONARY: return "dictionary";
      case OBJ_CLOSURE:
      case OBJ_BOUND_METHOD:
      case OBJ_NATIVE:
      case OBJ_FUNCTION: return "function";
      case OBJ_TENSOR: return "number";
      default: return "object";
    }
  }
  return "null";
}

static bool actorFindMethod(ObjClass* klass, ObjString* name, Value* out) {
  return tableGet(&klass->methods, name, out) && IS_CLOSURE(*out);
}

bool actorDispatch(VM* pVM, bool isRequest) {
  // Stack on entry: [receiver, message] (message on top). Both
  // stay rooted there during method-name allocations below.
  Value message = peek(pVM, 0);
  Value receiver = peek(pVM, 1);

  // Channels share the ! / ? operators with actors. The
  // runtime is synchronous, so sends/receives never block:
  // full/empty/closed misuse is a loud (catchable) error.
  // On success the stack becomes [result] with no call frame
  // pushed (the caller's LOAD_FRAME/DISPATCH just continues).
  if (IS_CHANNEL(receiver)) {
    ObjChannel* channel = AS_CHANNEL(receiver);
    if (!isRequest) {
      if (channel->isClosed) {
        runtimeError(pVM, "Send on closed channel.");
        return false;
      }
      if (channel->capacity == 0 || channel->count >= channel->capacity) {
        runtimeError(pVM, "Channel full (capacity %d): synchronous send cannot block.",
                     channel->capacity);
        return false;
      }
      channel->buffer[channel->tail] = message;
      channel->tail = (channel->tail + 1) % channel->capacity;
      channel->count++;
      pop(pVM);
      pop(pVM);
      push(pVM, NIL_VAL);
      return true;
    }
    if (channel->count == 0) {
      runtimeError(pVM, "%s", channel->isClosed
                                  ? "Receive on closed channel."
                                  : "Channel empty: synchronous receive cannot block.");
      return false;
    }
    Value value = channel->buffer[channel->head];
    channel->buffer[channel->head] = NULL_VAL;
    channel->head = (channel->head + 1) % channel->capacity;
    channel->count--;
    pop(pVM);
    pop(pVM);
    push(pVM, value);
    return true;
  }

  if (!IS_INSTANCE(receiver)) {
    runtimeError(pVM, "Actor %s target must be an actor instance.",
                 isRequest ? "request" : "send");
    return false;
  }

  ObjInstance* instance = AS_INSTANCE(receiver);
  ObjClass* klass = instance->klass;

  const char* tag = IS_STRING(message) ? AS_STRING(message)->chars
                                       : actorPayloadTypeName(message);

  // 1) Named handler for this tag: receive$<tag> (0 params).
  {
    char nameBuf[512];
    snprintf(nameBuf, sizeof(nameBuf), "receive$%s", tag);
    ObjString* nameStr = copyString(nameBuf, (int)strlen(nameBuf));
    Value method;
    if (actorFindMethod(klass, nameStr, &method)) {
      pop(pVM); // drop message; receiver becomes the call slot
      return call(AS_CLOSURE(method), 0, pVM);
    }
  }

  // 2) Typed generic handler: receive$type:<typename> (1 param).
  //    Checked for every payload type (typename is "string" for
  //    string payloads) once no named handler matched the tag,
  //    so receive(msg: string) fires for payloads that are not
  //    named tags instead of being shadowed by tag dispatch.
  {
    const char* typeName = actorPayloadTypeName(message);
    char nameBuf[512];
    snprintf(nameBuf, sizeof(nameBuf), "receive$type:%s", typeName);
    ObjString* nameStr = copyString(nameBuf, (int)strlen(nameBuf));
    Value method;
    if (actorFindMethod(klass, nameStr, &method)) {
      ObjClosure* handler = AS_CLOSURE(method);
      if (handler->function->arity == 1) {
        return call(handler, 1, pVM); // stack already [receiver, payload]
      }
      pop(pVM);
      return call(handler, 0, pVM);
    }
  }

  // 3) Catch-all generic handler: receive$* (1 param). Named
  //    (string-tag) messages deliver the tag string as payload.
  {
    ObjString* nameStr = copyString("receive$*", (int)strlen("receive$*"));
    Value method;
    if (actorFindMethod(klass, nameStr, &method)) {
      ObjClosure* handler = AS_CLOSURE(method);
      if (handler->function->arity == 1) {
        return call(handler, 1, pVM); // stack already [receiver, payload]
      }
      pop(pVM);
      return call(handler, 0, pVM);
    }
  }

  runtimeError(pVM, "Actor '%s' has no handler for %s '%s'.",
               klass->name->chars,
               isRequest ? "request" : "message", tag);
  return false;
}
