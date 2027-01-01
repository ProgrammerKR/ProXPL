// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#include <time.h>
#include "../include/gc.h"
#include "../include/object.h"
#include "../include/compiler.h"
#include "../include/table.h"
#include "../include/memory.h"
#include "../include/vm.h"

#ifdef DEBUG_LOG_GC
#include "../include/debug.h"
#endif

#define GC_HEAP_GROW_FACTOR 2

/* All collector state lives on the VM struct (gray stack, byte
 * accounting, next-GC threshold, re-entrancy guard) and every
 * allocation/marking entry point takes the VM explicitly
 * (upstream issue #39): two VM instances never share collector
 * state, and this file holds no module-level GC state.
 *
 * Root-marking hooks for the scheduler, supervisor, and compiler
 * subsystems mark additional roots (their queues/stacks remain
 * module-global by design); they receive the VM being collected.
 * See gc.h for the ownership rules and the documented residual
 * global coupling in object constructors/chunk buffers. */

extern void markSchedulerRoots(VM* pvm);
extern void markSupervisorRoots(VM* pvm);

void initGC(VM* pvm) {
    pvm->gcInProgress = false;
    pvm->grayCount = 0;
    pvm->grayCapacity = 0;
    pvm->grayStack = NULL;
    pvm->bytesAllocated = 0;
    pvm->nextGC = 1024 * 1024;
}

void* reallocate(VM* pvm, void* pointer, size_t oldSize, size_t newSize) {
    if (pvm != NULL) {
        if (newSize > oldSize) {
            pvm->bytesAllocated += (newSize - oldSize);
            if (pvm->metrics.profileMode && pvm->bytesAllocated > pvm->metrics.peakMemory) {
                pvm->metrics.peakMemory = pvm->bytesAllocated;
            }
        } else {
            size_t diff = oldSize - newSize;
            if (pvm->bytesAllocated >= diff) {
                pvm->bytesAllocated -= diff;
            } else {
                pvm->bytesAllocated = 0;
            }
        }

        if (newSize > oldSize && !pvm->gcInProgress) {
#ifdef DEBUG_STRESS_GC
            collectGarbage(pvm);
#endif
            if (pvm->bytesAllocated > pvm->nextGC) {
                collectGarbage(pvm);
            }
        }
    }

    if (newSize == 0) {
        if (pointer == NULL) return NULL;
        free(pointer);
        return NULL;
    }

    void* result = realloc(pointer, newSize);
    if (result == NULL) {
        fprintf(stderr, "Fatal: Out of memory.\n");
        exit(1);
    }
    return result;
}

void markObject(VM* pvm, Obj* object) {
    if (object == NULL) return;
    if (object->isMarked) return;

#ifdef DEBUG_LOG_GC
    printf("%p mark ", (void*)object);
    printObject(OBJ_VAL(object));
    printf("\n");
#endif

    object->isMarked = true;

    if (pvm == NULL) return;
    if (pvm->grayCapacity < pvm->grayCount + 1) {
        pvm->grayCapacity = GROW_CAPACITY(pvm->grayCapacity);
        pvm->grayStack = (Obj**)realloc(pvm->grayStack, sizeof(Obj*) * pvm->grayCapacity);
        if (pvm->grayStack == NULL) {
            fprintf(stderr, "Fatal: Out of memory for gray stack.\n");
            exit(1);
        }
    }
    pvm->grayStack[pvm->grayCount++] = object;
}

void markValue(VM* pvm, Value value) {
    if (IS_OBJ(value)) markObject(pvm, AS_OBJ(value));
}

static void markArray(VM* pvm, ValueArray* array) {
    for (int i = 0; i < array->count; i++) {
        markValue(pvm, array->values[i]);
    }
}

static void blackenObject(VM* pvm, Obj* object) {
#ifdef DEBUG_LOG_GC
    printf("%p blacken ", (void*)object);
    printObject(OBJ_VAL(object));
    printf("\n");
#endif

    switch (object->type) {
        case OBJ_NATIVE:
        case OBJ_STRING:
            break;
        case OBJ_FUNCTION: {
            ObjFunction* function = (ObjFunction*)object;
            markObject(pvm, (Obj*)function->name);
            markObject(pvm, (Obj*)function->ownerClass);
            markArray(pvm, &function->chunk.constants);
            break;
        }
        case OBJ_MODULE: {
            ObjModule* module = (ObjModule*)object;
            markObject(pvm, (Obj*)module->name);
            markTable(pvm, &module->exports);
            break;
        }
        case OBJ_FOREIGN: {
            ObjForeign* foreign = (ObjForeign*)object;
            markObject(pvm, (Obj*)foreign->name);
            break;
        }
        case OBJ_CLOSURE: {
            ObjClosure* closure = (ObjClosure*)object;
            markObject(pvm, (Obj*)closure->function);
            if (closure->upvalues != NULL) {
                for (int i = 0; i < closure->upvalueCount; i++) {
                    markObject(pvm, (Obj*)closure->upvalues[i]);
                }
            }
            break;
        }
        case OBJ_UPVALUE:
            markValue(pvm, ((ObjUpvalue*)object)->closed);
            break;
        case OBJ_CLASS: {
            struct ObjClass* klass = (struct ObjClass*)object;
            markObject(pvm, (Obj*)klass->name);
            markTable(pvm, &klass->methods);
            for (int i = 0; i < klass->interfaceCount; i++) {
                markValue(pvm, klass->interfaces[i]);
            }
            break;
        }
        case OBJ_INTERFACE: {
            ObjInterface* interface = (ObjInterface*)object;
            markObject(pvm, (Obj*)interface->name);
            markTable(pvm, &interface->methods);
            break;
        }
        case OBJ_TASK: {
            struct ObjTask* task = (struct ObjTask*)object;
            markValue(pvm, task->result);
            if (task->next != NULL) markObject(pvm, (Obj*)task->next);
            break;
        }
        case OBJ_INSTANCE: {
            struct ObjInstance* instance = (struct ObjInstance*)object;
            markObject(pvm, (Obj*)instance->klass);
            markTable(pvm, &instance->fields);
            break;
        }
        case OBJ_BOUND_METHOD: {
            struct ObjBoundMethod* bound = (struct ObjBoundMethod*)object;
            markValue(pvm, bound->receiver);
            markObject(pvm, (Obj*)bound->method);
            break;
        }
        case OBJ_LIST: {
            struct ObjList* list = (struct ObjList*)object;
            for (int i = 0; i < list->count; i++) {
                markValue(pvm, list->items[i]);
            }
            break;
        }
        case OBJ_INTENT: {
            ObjIntent* intent = (ObjIntent*)object;
            markObject(pvm, (Obj*)intent->name);
            for (int i = 0; i < intent->resolverCount; i++) {
                markObject(pvm, (Obj*)intent->resolvers[i]);
            }
            break;
        }
        case OBJ_RESOLVER: {
            ObjResolver* resolver = (ObjResolver*)object;
            markObject(pvm, (Obj*)resolver->name);
            markObject(pvm, (Obj*)resolver->handler);
            for (int i = 0; i < resolver->patternCount; i++) {
                if (!resolver->patterns[i].isBinder) {
                    markValue(pvm, resolver->patterns[i].literal);
                }
            }
            break;
        }
        case OBJ_CONTEXT: {
            ObjContext* context = (ObjContext*)object;
            markObject(pvm, (Obj*)context->name);
            markTable(pvm, &context->layers);
            break;
        }
        case OBJ_LAYER: {
            ObjLayer* layer = (ObjLayer*)object;
            markObject(pvm, (Obj*)layer->name);
            markTable(pvm, &layer->methods);
            break;
        }
        case OBJ_DICTIONARY: {
            struct ObjDictionary* dict = (struct ObjDictionary*)object;
            markTable(pvm, &dict->items);
            break;
        }
        case OBJ_TENSOR:
            break;
        case OBJ_ACTOR: {
            ObjActor* actor = (ObjActor*)object;
            markObject(pvm, (Obj*)actor->name);
            markTable(pvm, &actor->fields);
            ObjMessage *msg = actor->mailboxHead;
            while(msg != NULL) {
                markValue(pvm, msg->payload);
                markValue(pvm, msg->sender);
                msg = msg->next;
            }
            break;
        }
        case OBJ_CHANNEL: {
            ObjChannel* channel = (ObjChannel*)object;
            if (channel->buffer) {
                for (int i = 0; i < channel->count; i++) {
                    int idx = (channel->head + i) % channel->capacity;
                    markValue(pvm, channel->buffer[idx]);
                }
            }
            if (channel->waitingReceivers != NULL) markObject(pvm, (Obj*)channel->waitingReceivers);
            if (channel->waitingSenders != NULL) markObject(pvm, (Obj*)channel->waitingSenders);
            break;
        }

        default:
            break;
    }
}

static void markRoots(VM* pvm) {
    for (Value* slot = pvm->stack; slot < pvm->stackTop; slot++) {
        markValue(pvm, *slot);
    }
    for (int i = 0; i < pvm->frameCount; i++) {
        markObject(pvm, (Obj*)pvm->frames[i].closure);
    }
    for (ObjUpvalue* upvalue = pvm->openUpvalues; upvalue != NULL; upvalue = upvalue->next) {
        markObject(pvm, (Obj*)upvalue);
    }
    markTable(pvm, &pvm->globals);
    markObject(pvm, (Obj*)pvm->initString);
    markObject(pvm, (Obj*)pvm->cliArgs);
    markTable(pvm, &pvm->importer.modules);
    for (int i = 0; i < pvm->activeContextCount; i++) {
        markObject(pvm, (Obj*)pvm->activeContextStack[i]);
    }
    markSchedulerRoots(pvm);
    markSupervisorRoots(pvm);
    markCompilerRoots(pvm);
}

static void traceReferences(VM* pvm) {
    while (pvm->grayCount > 0) {
        Obj* object = pvm->grayStack[--pvm->grayCount];
        if (object != NULL) blackenObject(pvm, object);
    }
}

static void freeObject(VM* pvm, Obj* object) {

#ifdef DEBUG_LOG_GC
    printf("%p free ", (void*)object);
    printObject(OBJ_VAL(object));
    printf("\n");
#endif

    switch (object->type) {
        case OBJ_STRING: {
            ObjString* string = (ObjString*)object;
            reallocate(pvm, object, sizeof(ObjString) + string->length + 1, 0);
            break;
        }
        case OBJ_FUNCTION: {
            ObjFunction* function = (ObjFunction*)object;
            if (function->cache != NULL) {
                reallocate(pvm, function->cache, sizeof(GICEntry) * function->chunk.count, 0);
            }
            freeChunk(&function->chunk);
            FREE(pvm, ObjFunction, object);
            break;
        }
        case OBJ_NATIVE: {
            FREE(pvm, ObjNative, object);
            break;
        }
        case OBJ_FOREIGN: {
            ObjForeign* foreign = (ObjForeign*)object;
            if (foreign->finalizer != NULL && foreign->library != NULL) {
                foreign->finalizer(foreign->library);
                foreign->library = NULL;
            }
            FREE(pvm, ObjForeign, object);
            break;
        }
        case OBJ_MODULE: {
            ObjModule* module = (ObjModule*)object;
            freeTable(&module->exports);
            FREE(pvm, ObjModule, object);
            break;
        }
        case OBJ_CLOSURE: {
            ObjClosure* closure = (ObjClosure*)object;
            if (closure->upvalues != NULL && closure->upvalueCount > 0) {
                FREE_ARRAY(pvm, ObjUpvalue*, closure->upvalues, closure->upvalueCount);
            }
            FREE(pvm, ObjClosure, object);
            break;
        }
        case OBJ_UPVALUE:
            FREE(pvm, ObjUpvalue, object);
            break;
        case OBJ_CLASS: {
            struct ObjClass* klass = (struct ObjClass*)object;
            freeTable(&klass->methods);
            if (klass->interfaces != NULL) {
                FREE_ARRAY(pvm, Value, klass->interfaces, klass->interfaceCount);
            }
            FREE(pvm, struct ObjClass, object);
            break;
        }
        case OBJ_INTERFACE: {
            ObjInterface* interface = (ObjInterface*)object;
            freeTable(&interface->methods);
            FREE(pvm, ObjInterface, object);
            break;
        }
        case OBJ_INSTANCE: {
            struct ObjInstance* instance = (struct ObjInstance*)object;
            freeTable(&instance->fields);
            FREE(pvm, struct ObjInstance, object);
            break;
        }
        case OBJ_BOUND_METHOD:
            FREE(pvm, struct ObjBoundMethod, object);
            break;
        case OBJ_LIST: {
            struct ObjList* list = (struct ObjList*)object;
            FREE_ARRAY(pvm, Value, list->items, list->capacity);
            FREE(pvm, struct ObjList, object);
            break;
        }
        case OBJ_DICTIONARY: {
            struct ObjDictionary* dict = (struct ObjDictionary*)object;
            freeTable(&dict->items);
            FREE(pvm, struct ObjDictionary, object);
            break;
        }
        case OBJ_CONTEXT: {
            ObjContext* context = (ObjContext*)object;
            freeTable(&context->layers);
            FREE(pvm, ObjContext, object);
            break;
        }
        case OBJ_LAYER: {
            ObjLayer* layer = (ObjLayer*)object;
            freeTable(&layer->methods);
            FREE(pvm, ObjLayer, object);
            break;
        }
        case OBJ_INTENT: {
            ObjIntent* intent = (ObjIntent*)object;
            if (intent->resolvers) {
                FREE_ARRAY(pvm, ObjResolver*, intent->resolvers, intent->resolverCapacity);
            }
            FREE(pvm, ObjIntent, object);
            break;
        }
        case OBJ_RESOLVER: {
            ObjResolver* resolver = (ObjResolver*)object;
            if (resolver->patterns) {
                FREE_ARRAY(pvm, ResolverPattern, resolver->patterns, resolver->patternCount);
            }
            FREE(pvm, ObjResolver, object);
            break;
        }
        case OBJ_TENSOR: {
            ObjTensor* tensor = (ObjTensor*)object;
            FREE_ARRAY(pvm, int, tensor->dims, tensor->dimCount);
            FREE_ARRAY(pvm, double, tensor->data, tensor->size);
            FREE(pvm, ObjTensor, object);
            break;
        }
        case OBJ_TASK: {
            FREE(pvm, struct ObjTask, object);
            break;
        }
        case OBJ_ACTOR: {
            ObjActor* actor = (ObjActor*)object;
            freeTable(&actor->fields);
            ObjMessage *msg = actor->mailboxHead;
            while (msg != NULL) {
                ObjMessage *next = msg->next;
                free(msg);
                msg = next;
            }
            FREE(pvm, ObjActor, object);
            break;
        }
        case OBJ_CHANNEL: {
            ObjChannel* channel = (ObjChannel*)object;
            if (channel->buffer) {
                FREE_ARRAY(pvm, Value, channel->buffer, channel->capacity);
            }
            FREE(pvm, ObjChannel, object);
            break;
        }
        default:
            FREE(pvm, Obj, object); // Fallback
            break;
    }
}

static void sweep(VM* pvm) {
    Obj* previous = NULL;
    Obj* object = pvm->objects;
    while (object != NULL) {
        if (object->isMarked) {
            object->isMarked = false;
            previous = object;
            object = object->next;
        } else {
            Obj* unreached = object;
            object = object->next;
            if (previous != NULL) {
                previous->next = object;
            } else {
                pvm->objects = object;
            }
            freeObject(pvm, unreached);
        }
    }
}

void collectGarbage(VM* pvm) {
    if (pvm == NULL || pvm->gcInProgress) return;
    pvm->gcInProgress = true;

    if (pvm->metrics.profileMode) {
        pvm->metrics.gcCycles++;
    }

#ifdef DEBUG_LOG_GC
    printf("-- gc begin\n");
    size_t before = pvm->bytesAllocated;
#endif

    clock_t start_time = clock();

    markRoots(pvm);
    traceReferences(pvm);

    tableRemoveWhite(&pvm->strings);

    sweep(pvm);

    pvm->nextGC = pvm->bytesAllocated * GC_HEAP_GROW_FACTOR;
    if (pvm->nextGC < 1024 * 1024) {
        pvm->nextGC = 1024 * 1024;
    }

    if (pvm->metrics.profileMode) {
        clock_t end_time = clock();
        pvm->metrics.totalGCPause += (double)(end_time - start_time) / CLOCKS_PER_SEC;
    }

#ifdef DEBUG_LOG_GC
    printf("-- gc end\n");
    printf("   collected %zu bytes (from %zu to %zu) next at %zu\n",
           before - pvm->bytesAllocated, before, pvm->bytesAllocated, pvm->nextGC);
#endif
    pvm->gcInProgress = false;
}

void freeObjects(VM* pvm) {
    if (pvm == NULL) return;
    Obj* object = pvm->objects;
    while (object != NULL) {
        Obj* next = object->next;
        freeObject(pvm, object);
        object = next;
    }

    pvm->objects = NULL;
    pvm->bytesAllocated = 0;
    free(pvm->grayStack);
    pvm->grayStack = NULL;
    pvm->grayCount = 0;
    pvm->grayCapacity = 0;
}
