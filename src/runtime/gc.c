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

/* GC self-state that is not per-VM: none. All collector state lives
 * on the VM struct (gray stack, byte accounting, next-GC threshold)
 * and every collector entry point takes the VM explicitly, so two
 * VM instances never share collector state (upstream issue #39).
 *
 * The remaining coupling to other subsystems is the root-marking
 * hooks below: scheduler and supervisor keep their pending-task
 * queues module-globally (threading those through would require
 * changing their ownership model), and the compiler keeps its
 * current-function depth. Those hooks mark additional roots for
 * the VM being collected. */

extern void markSchedulerRoots(VM* pvm);
extern void markSupervisorRoots(VM* pvm);

static bool gcInProgress = false; /* re-entrancy guard, see collectGarbage() */

/* The VM whose allocation is currently being accounted/marked.
 * reallocate() and markObject() are called from dozens of sites
 * that do not thread a VM pointer (allocators, stdlib natives,
 * table/string helpers), so the collector resolves "this
 * allocation belongs to which VM" through this single pointer.
 * It is set by collectGarbage() for its duration and otherwise
 * points at the VM most recently initialized/entered. This is
 * the one deliberate piece of module-level state: with the
 * single-interpreter runtime (cli: one VM; tests: sequential
 * VMs) it never mixes VMs, and it is documented here rather
 * than hidden inside scattered `extern VM vm` references. */
static VM* activeVM = NULL;

static VM* gcVM(void) {
    return activeVM;
}

void initGC(VM* pvm) {
    activeVM = pvm;
    pvm->grayCount = 0;
    pvm->grayCapacity = 0;
    pvm->grayStack = NULL;
    pvm->bytesAllocated = 0;
    pvm->nextGC = 1024 * 1024;
}

void* reallocate(void* pointer, size_t oldSize, size_t newSize) {
    VM* pvm = gcVM();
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

        if (newSize > oldSize && !gcInProgress) {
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

void markObject(Obj* object) {
    if (object == NULL) return;
    if (object->isMarked) return;

#ifdef DEBUG_LOG_GC
    printf("%p mark ", (void*)object);
    printObject(OBJ_VAL(object));
    printf("\n");
#endif

    object->isMarked = true;

    {
        VM* pvm = gcVM();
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
}

void markValue(Value value) {
    if (IS_OBJ(value)) markObject(AS_OBJ(value));
}

static void markArray(ValueArray* array) {
    for (int i = 0; i < array->count; i++) {
        markValue(array->values[i]);
    }
}

static void blackenObject(Obj* object) {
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
            markObject((Obj*)function->name);
            markObject((Obj*)function->ownerClass);
            markArray(&function->chunk.constants);
            break;
        }
        case OBJ_MODULE: {
            ObjModule* module = (ObjModule*)object;
            markObject((Obj*)module->name);
            markTable(&module->exports);
            break;
        }
        case OBJ_FOREIGN: {
            ObjForeign* foreign = (ObjForeign*)object;
            markObject((Obj*)foreign->name);
            break;
        }
        case OBJ_CLOSURE: {
            ObjClosure* closure = (ObjClosure*)object;
            markObject((Obj*)closure->function);
            if (closure->upvalues != NULL) {
                for (int i = 0; i < closure->upvalueCount; i++) {
                    markObject((Obj*)closure->upvalues[i]);
                }
            }
            break;
        }
        case OBJ_UPVALUE:
            markValue(((ObjUpvalue*)object)->closed);
            break;
        case OBJ_CLASS: {
            struct ObjClass* klass = (struct ObjClass*)object;
            markObject((Obj*)klass->name);
            markTable(&klass->methods);
            for (int i = 0; i < klass->interfaceCount; i++) {
                markValue(klass->interfaces[i]);
            }
            break;
        }
        case OBJ_INTERFACE: {
            ObjInterface* interface = (ObjInterface*)object;
            markObject((Obj*)interface->name);
            markTable(&interface->methods);
            break;
        }
        case OBJ_TASK: {
            struct ObjTask* task = (struct ObjTask*)object;
            markValue(task->result);
            if (task->next != NULL) markObject((Obj*)task->next);
            break;
        }
        case OBJ_INSTANCE: {
            struct ObjInstance* instance = (struct ObjInstance*)object;
            markObject((Obj*)instance->klass);
            markTable(&instance->fields);
            break;
        }
        case OBJ_BOUND_METHOD: {
            struct ObjBoundMethod* bound = (struct ObjBoundMethod*)object;
            markValue(bound->receiver);
            markObject((Obj*)bound->method);
            break;
        }
        case OBJ_LIST: {
            struct ObjList* list = (struct ObjList*)object;
            for (int i = 0; i < list->count; i++) {
                markValue(list->items[i]);
            }
            break;
        }
        case OBJ_INTENT: {
            ObjIntent* intent = (ObjIntent*)object;
            markObject((Obj*)intent->name);
            for (int i = 0; i < intent->resolverCount; i++) {
                markObject((Obj*)intent->resolvers[i]);
            }
            break;
        }
        case OBJ_RESOLVER: {
            ObjResolver* resolver = (ObjResolver*)object;
            markObject((Obj*)resolver->name);
            markObject((Obj*)resolver->handler);
            break;
        }
        case OBJ_CONTEXT: {
            ObjContext* context = (ObjContext*)object;
            markObject((Obj*)context->name);
            markTable(&context->layers);
            break;
        }
        case OBJ_LAYER: {
            ObjLayer* layer = (ObjLayer*)object;
            markObject((Obj*)layer->name);
            markTable(&layer->methods);
            break;
        }
        case OBJ_DICTIONARY: {
            struct ObjDictionary* dict = (struct ObjDictionary*)object;
            markTable(&dict->items);
            break;
        }
        case OBJ_TENSOR:
            break;
        case OBJ_ACTOR: {
            ObjActor* actor = (ObjActor*)object;
            markObject((Obj*)actor->name);
            markTable(&actor->fields);
            ObjMessage *msg = actor->mailboxHead;
            while(msg != NULL) {
                markValue(msg->payload);
                markValue(msg->sender);
                msg = msg->next;
            }
            break;
        }
        case OBJ_CHANNEL: {
            ObjChannel* channel = (ObjChannel*)object;
            if (channel->buffer) {
                for (int i = 0; i < channel->count; i++) {
                    int idx = (channel->head + i) % channel->capacity;
                    markValue(channel->buffer[idx]);
                }
            }
            if (channel->waitingReceivers != NULL) markObject((Obj*)channel->waitingReceivers);
            if (channel->waitingSenders != NULL) markObject((Obj*)channel->waitingSenders);
            break;
        }

        default:
            break;
    }
}

static void markRoots(VM* pvm) {
    for (Value* slot = pvm->stack; slot < pvm->stackTop; slot++) {
        markValue(*slot);
    }
    for (int i = 0; i < pvm->frameCount; i++) {
        markObject((Obj*)pvm->frames[i].closure);
    }
    for (ObjUpvalue* upvalue = pvm->openUpvalues; upvalue != NULL; upvalue = upvalue->next) {
        markObject((Obj*)upvalue);
    }
    markTable(&pvm->globals);
    markObject((Obj*)pvm->initString);
    markObject((Obj*)pvm->cliArgs);
    markTable(&pvm->importer.modules);
    for (int i = 0; i < pvm->activeContextCount; i++) {
        markObject((Obj*)pvm->activeContextStack[i]);
    }
    markSchedulerRoots(pvm);
    markSupervisorRoots(pvm);
    markCompilerRoots();
}

static void traceReferences(VM* pvm) {
    while (pvm->grayCount > 0) {
        Obj* object = pvm->grayStack[--pvm->grayCount];
        if (object != NULL) blackenObject(object);
    }
}

static void freeObject(Obj* object) {

#ifdef DEBUG_LOG_GC
    printf("%p free ", (void*)object);
    printObject(OBJ_VAL(object));
    printf("\n");
#endif

    switch (object->type) {
        case OBJ_STRING: {
            ObjString* string = (ObjString*)object;
            reallocate(object, sizeof(ObjString) + string->length + 1, 0);
            break;
        }
        case OBJ_FUNCTION: {
            ObjFunction* function = (ObjFunction*)object;
            if (function->cache != NULL) {
                reallocate(function->cache, sizeof(GICEntry) * function->chunk.count, 0);
            }
            freeChunk(&function->chunk);
            FREE(ObjFunction, object);
            break;
        }
        case OBJ_NATIVE: {
            FREE(ObjNative, object);
            break;
        }
        case OBJ_FOREIGN: {
            ObjForeign* foreign = (ObjForeign*)object;
            if (foreign->finalizer != NULL && foreign->library != NULL) {
                foreign->finalizer(foreign->library);
                foreign->library = NULL;
            }
            FREE(ObjForeign, object);
            break;
        }
        case OBJ_MODULE: {
            ObjModule* module = (ObjModule*)object;
            freeTable(&module->exports);
            FREE(ObjModule, object);
            break;
        }
        case OBJ_CLOSURE: {
            ObjClosure* closure = (ObjClosure*)object;
            if (closure->upvalues != NULL && closure->upvalueCount > 0) {
                FREE_ARRAY(ObjUpvalue*, closure->upvalues, closure->upvalueCount);
            }
            FREE(ObjClosure, object);
            break;
        }
        case OBJ_UPVALUE:
            FREE(ObjUpvalue, object);
            break;
        case OBJ_CLASS: {
            struct ObjClass* klass = (struct ObjClass*)object;
            freeTable(&klass->methods);
            if (klass->interfaces != NULL) {
                FREE_ARRAY(Value, klass->interfaces, klass->interfaceCount);
            }
            FREE(struct ObjClass, object);
            break;
        }
        case OBJ_INTERFACE: {
            ObjInterface* interface = (ObjInterface*)object;
            freeTable(&interface->methods);
            FREE(ObjInterface, object);
            break;
        }
        case OBJ_INSTANCE: {
            struct ObjInstance* instance = (struct ObjInstance*)object;
            freeTable(&instance->fields);
            FREE(struct ObjInstance, object);
            break;
        }
        case OBJ_BOUND_METHOD:
            FREE(struct ObjBoundMethod, object);
            break;
        case OBJ_LIST: {
            struct ObjList* list = (struct ObjList*)object;
            FREE_ARRAY(Value, list->items, list->capacity);
            FREE(struct ObjList, object);
            break;
        }
        case OBJ_DICTIONARY: {
            struct ObjDictionary* dict = (struct ObjDictionary*)object;
            freeTable(&dict->items);
            FREE(struct ObjDictionary, object);
            break;
        }
        case OBJ_CONTEXT: {
            ObjContext* context = (ObjContext*)object;
            freeTable(&context->layers);
            FREE(ObjContext, object);
            break;
        }
        case OBJ_LAYER: {
            ObjLayer* layer = (ObjLayer*)object;
            freeTable(&layer->methods);
            FREE(ObjLayer, object);
            break;
        }
        case OBJ_INTENT: {
            ObjIntent* intent = (ObjIntent*)object;
            if (intent->resolvers) {
                FREE_ARRAY(ObjClosure*, intent->resolvers, intent->resolverCapacity);
            }
            FREE(ObjIntent, object);
            break;
        }
        case OBJ_RESOLVER: {
            FREE(ObjResolver, object);
            break;
        }
        case OBJ_TENSOR: {
            ObjTensor* tensor = (ObjTensor*)object;
            FREE_ARRAY(int, tensor->dims, tensor->dimCount);
            FREE_ARRAY(double, tensor->data, tensor->size);
            FREE(ObjTensor, object);
            break;
        }
        case OBJ_TASK: {
            FREE(struct ObjTask, object);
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
            FREE(ObjActor, object);
            break;
        }
        case OBJ_CHANNEL: {
            ObjChannel* channel = (ObjChannel*)object;
            if (channel->buffer) {
                FREE_ARRAY(Value, channel->buffer, channel->capacity);
            }
            FREE(ObjChannel, object);
            break;
        }
        default:
            FREE(Obj, object); // Fallback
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
            freeObject(unreached);
        }
    }
}

void collectGarbage(VM* pvm) {
    if (pvm == NULL || gcInProgress) return;
    gcInProgress = true;
    VM* previousActive = activeVM;
    activeVM = pvm;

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
    activeVM = previousActive;
    gcInProgress = false;
}

void freeObjects(VM* pvm) {
    if (pvm == NULL) return;
    Obj* object = pvm->objects;
    while (object != NULL) {
        Obj* next = object->next;
        freeObject(object);
        object = next;
    }

    pvm->objects = NULL;
    pvm->bytesAllocated = 0;
    free(pvm->grayStack);
    pvm->grayStack = NULL;
    pvm->grayCount = 0;
    pvm->grayCapacity = 0;
}
