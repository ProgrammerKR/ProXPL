// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-27
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

#include "../../include/object.h"
#include "../../include/value.h"
#include "../../include/gc.h"
#include <stdio.h>
#include <stdlib.h>
#ifdef _MSC_VER
#include <intrin.h>
#include <windows.h>
#define atomic_size_t size_t
#define atomic_int int
#define _Atomic(X) X
#define atomic_init(A, V) (*(A) = (V))
#define atomic_load(A) (*(A))
#define atomic_load_explicit(A, M) (*(A))
#define atomic_store_explicit(A, V, M) (*(A) = (V))
#define atomic_thread_fence(M) MemoryBarrier()
#define memory_order_relaxed 0
#define memory_order_acquire 0
#define memory_order_release 0
#define memory_order_seq_cst 0
static inline bool atomic_compare_exchange_strong_explicit(size_t volatile* a, size_t* e, size_t d, int m1, int m2) {
    (void)m1; (void)m2;
#ifdef _WIN64
    size_t prev = (size_t)_InterlockedCompareExchange64((volatile __int64*)a, (__int64)d, (__int64)*e);
#else
    size_t prev = (size_t)_InterlockedCompareExchange((volatile long*)a, (long)d, (long)*e);
#endif
    if (prev == *e) return true;
    *e = prev;
    return false;
}
#else
#include <stdatomic.h>
#endif

// ----------------------------------------------------------------------------
// WORK-STEALING SCHEDULER (Chase-Lev Deque)
// ----------------------------------------------------------------------------

#define DEQUE_CAPACITY 1024
#define MAX_WORKERS 8

typedef struct {
    atomic_size_t top;
    atomic_size_t bottom;
    _Atomic(ObjTask*) buffer[DEQUE_CAPACITY];
} WorkerDeque;

// Global set of deques, one per worker (thread)
static WorkerDeque workers[MAX_WORKERS];
static atomic_int worker_count = 1; // Default to 1 (Main Thread) until we have thread pool

// Thread-Local ID
// In a real implementation with pthreads/WinThreads, this would be set on thread start.
// For now, we simulate with a global index since we run single-threaded in this environment.
// _Thread_local int thread_id = 0;
// We use a fallback macro for portability if C11 threads aren't fully set up
#if defined(__GNUC__) || defined(__clang__)
__thread int thread_id = 0;
#elif defined(_MSC_VER)
__declspec(thread) int thread_id = 0;
#else
int thread_id = 0; // Fallback for single thread
#endif

void scheduler_init(int worker_id) {
    if (worker_id < 0 || worker_id >= MAX_WORKERS) worker_id = 0;
    thread_id = worker_id;
    atomic_init(&workers[worker_id].top, 0);
    atomic_init(&workers[worker_id].bottom, 0);
}

static void deque_push_bottom(WorkerDeque* deque, ObjTask* task) {
    size_t b = atomic_load_explicit(&deque->bottom, memory_order_relaxed);
    size_t t = atomic_load_explicit(&deque->top, memory_order_acquire);
    
    if (b - t > DEQUE_CAPACITY - 1) {
        // Queue full. For now, panic.
        // Real impl: Resize/Overflow buffer
        fprintf(stderr, "Scheduler Panic: Worker %d Deque Full!\n", thread_id);
        exit(1);
    }
    
    atomic_store_explicit(&deque->buffer[b % DEQUE_CAPACITY], task, memory_order_relaxed);
    atomic_thread_fence(memory_order_release);
    atomic_store_explicit(&deque->bottom, b + 1, memory_order_relaxed);
}

static ObjTask* deque_take_bottom(WorkerDeque* deque) {
    size_t b_cur = atomic_load_explicit(&deque->bottom, memory_order_relaxed);
    if (b_cur == 0) return NULL;
    size_t b = b_cur - 1;
    atomic_store_explicit(&deque->bottom, b, memory_order_relaxed);
    atomic_thread_fence(memory_order_seq_cst);
    
    size_t t = atomic_load_explicit(&deque->top, memory_order_relaxed);
    
    if (t > b) {
        // Empty
        atomic_store_explicit(&deque->bottom, b + 1, memory_order_relaxed);
        return NULL;
    }
    
    ObjTask* task = atomic_load_explicit(&deque->buffer[b % DEQUE_CAPACITY], memory_order_relaxed);
    
    if (t == b) {
        // Single item, race against steal
        if (!atomic_compare_exchange_strong_explicit(&deque->top, &t, t + 1, 
                                                     memory_order_seq_cst, memory_order_relaxed)) {
            // Lost race
             atomic_store_explicit(&deque->bottom, b + 1, memory_order_relaxed);
             return NULL;
        }
        atomic_store_explicit(&deque->bottom, b + 1, memory_order_relaxed);
    }
    
    return task;
}

static ObjTask* deque_steal(WorkerDeque* deque) {
    size_t t = atomic_load_explicit(&deque->top, memory_order_acquire);
    atomic_thread_fence(memory_order_seq_cst);
    size_t b = atomic_load_explicit(&deque->bottom, memory_order_acquire);
    
    if (t >= b) return NULL;
    
    ObjTask* task = atomic_load_explicit(&deque->buffer[t % DEQUE_CAPACITY], memory_order_relaxed);
    
    if (!atomic_compare_exchange_strong_explicit(&deque->top, &t, t + 1,
                                                 memory_order_seq_cst, memory_order_relaxed)) {
        return NULL; // Failed to steal
    }
    
    return task;
}

// ----------------------------------------------------------------------------
// PUBLIC API
// ----------------------------------------------------------------------------

static ObjTask* currentTask = NULL;

void markSchedulerRoots(VM* pvm) {
    (void)pvm; /* markings route through the GC's active VM (gc.c) */
    if (currentTask != NULL) {
        markObject((Obj*)currentTask);
    }
    int count = atomic_load(&worker_count);
    if (count > MAX_WORKERS) count = MAX_WORKERS;
    for (int i = 0; i < count; i++) {
        size_t t = atomic_load_explicit(&workers[i].top, memory_order_acquire);
        size_t b = atomic_load_explicit(&workers[i].bottom, memory_order_acquire);
        for (size_t idx = t; idx < b; idx++) {
            ObjTask* task = atomic_load_explicit(&workers[i].buffer[idx % DEQUE_CAPACITY], memory_order_relaxed);
            if (task != NULL) {
                markObject((Obj*)task);
            }
        }
    }
}

void scheduler_enqueue(ObjTask* task) {
    if (task == NULL || task->completed) return;
    int wid = (thread_id >= 0 && thread_id < MAX_WORKERS) ? thread_id : 0;
    deque_push_bottom(&workers[wid], task);
}

// Try to find a task: Local -> Global/Steal
static ObjTask* find_task() {
    // 1. Try Local
    ObjTask* task = deque_take_bottom(&workers[thread_id]);
    if (task) return task;
    
    // 2. Try Steal (Work Stealing)
    int count = atomic_load(&worker_count);
    for (int i = 0; i < count; i++) {
        if (i == thread_id) continue;
        task = deque_steal(&workers[i]);
        if (task) return task;
    }
    
    return NULL;
}

void scheduler_run() {
    while (1) {
        ObjTask* task = find_task();
        if (!task) break; // In real impl: park/sleep
        
        currentTask = task;
        // Resume
        if (task->coroHandle && task->resume) {
             task->resume(task->coroHandle);
        }
        currentTask = NULL;
        
        // If simulated single-thread, we might break if all queues empty
        // But for "google scale", we assume persistence.
        // Here we break if idle to return control to main (for testing/CLI)
        // Check if ALL queues empty?
        // For CLI 'run_and_wait', we just loop until done.
    }
}

// Runtime helpers called from LLVM

void prox_rt_await(Value taskVal) {
    if (!IS_TASK(taskVal)) {
        printf("Runtime Error: Awaiting non-task value.\n");
        exit(1);
    }
    ObjTask* target = AS_TASK(taskVal);
    
    if (target->completed) {
        if (currentTask) scheduler_enqueue(currentTask);
    } else {
        // In full impl: Add currentTask to target->waiters
        // For now: Re-enqueue (Busy-wait optimization)
        if (currentTask) scheduler_enqueue(currentTask);
    }
}

Value prox_rt_new_task(void* hdl, ResumeFn resume) {
    ObjTask* task = newTask(hdl, resume);
    scheduler_enqueue(task);
    return OBJ_VAL(task);
}

// Helper to bridge main synchronous code to async world
Value prox_rt_run_and_wait(Value taskVal) {
    if (!IS_TASK(taskVal)) {
        printf("Runtime Error: Awaiting non-task value in sync context.\n");
        exit(1);
    }
    ObjTask* task = AS_TASK(taskVal);
    scheduler_enqueue(task);
    
    // Run until this specific task is done
    // This is a blocking call for the main thread
    while (!task->completed) {
        ObjTask* work = find_task();
        if (work) {
            currentTask = work;
            if (work->coroHandle && work->resume) {
                work->resume(work->coroHandle);
            }
            currentTask = NULL;
        } else {
            fprintf(stderr, "Runtime Error: Scheduler deadlock or uncompleted suspended task.\n");
            break;
        }
    }
    return task->result;
}

// ----------------------------------------------------------------------------
// CHANNELS (Concurrency Core)
// ----------------------------------------------------------------------------

void channel_send(ObjChannel* channel, Value value) {
    if (!channel) return;
    if (channel->isClosed) {
        fprintf(stderr, "Runtime Panic: Send on closed channel.\n");
        exit(1);
    }
    
    if (channel->capacity <= 0) {
        // Unbuffered channel: cannot store without buffered slot; park sender and wake receiver if waiting
        if (channel->waitingReceivers) {
            ObjTask* t = channel->waitingReceivers;
            channel->waitingReceivers = t->next;
            t->next = NULL;
            t->result = value;
            scheduler_enqueue(t);
            return;
        }
        if (currentTask) {
            currentTask->next = channel->waitingSenders;
            channel->waitingSenders = currentTask;
        }
        return;
    }

    if (channel->count == channel->capacity) {
        if (currentTask) {
            currentTask->next = channel->waitingSenders;
            channel->waitingSenders = currentTask;
        }
        return; // Yield back, caller must retry
    }
    
    channel->buffer[channel->tail] = value;
    channel->tail = (channel->tail + 1) % channel->capacity;
    channel->count++;
    
    // Wake receiver
    if (channel->waitingReceivers) {
        ObjTask* t = channel->waitingReceivers;
        channel->waitingReceivers = t->next;
        t->next = NULL;
        scheduler_enqueue(t);
    }
}

Value channel_receive(ObjChannel* channel) {
    if (channel->count == 0) {
        if (channel->isClosed) return NULL_VAL; // Channel closed and empty
        
        // Park current task
        if (currentTask) {
            currentTask->next = channel->waitingReceivers;
            channel->waitingReceivers = currentTask;
            // Caller (LLVM) should yield
        }
        return NULL_VAL; // Indicate pending
    }
    
    Value val = channel->buffer[channel->head];
    channel->head = (channel->head + 1) % channel->capacity;
    channel->count--;
    
    // Wake sender
    if (channel->waitingSenders) {
        ObjTask* t = channel->waitingSenders;
        channel->waitingSenders = t->next;
        t->next = NULL;
        scheduler_enqueue(t);
    }
    return val;
}

void channel_close(ObjChannel* channel) {
    channel->isClosed = true;
    // Wake all receivers
    while (channel->waitingReceivers) {
        ObjTask* t = channel->waitingReceivers;
        channel->waitingReceivers = t->next;
        t->next = NULL;
        scheduler_enqueue(t);
    }
    // Wake all senders (they will panic on send)
    while (channel->waitingSenders) {
        ObjTask* t = channel->waitingSenders;
        channel->waitingSenders = t->next;
        t->next = NULL;
        scheduler_enqueue(t);
    }
}

// ----------------------------------------------------------------------------
// ACTORS (Concurrency Core)
// ----------------------------------------------------------------------------

void actor_send(ObjActor* actor, Value payload) {
    if (!actor) return;
    ObjMessage* msg = (ObjMessage*)malloc(sizeof(ObjMessage));
    if (!msg) {
        fprintf(stderr, "Fatal: Out of memory allocating actor message.\n");
        exit(1);
    }
    msg->payload = payload;
    msg->sender = currentTask ? OBJ_VAL(currentTask) : NULL_VAL;
    msg->next = NULL;
    
    // Simplistic queue logic without locks (assumes single threaded stub or atomic queue in future)
    if (actor->mailboxTail == NULL) {
        actor->mailboxHead = msg;
        actor->mailboxTail = msg;
    } else {
        actor->mailboxTail->next = msg;
        actor->mailboxTail = msg;
    }
    actor->mailboxCount++;
    
    // If actor is not processing, schedule it.
    // In ProXPL, an Actor might be a Task itself or scheduled differently.
    // We'll enqueue a task representing the actor's receive loop if it's idle.
    if (!actor->isProcessing) {
        actor->isProcessing = true;
        // The runtime should spawn or wake up the actor's processing task here.
    }
}

Value actor_receive(ObjActor* actor) {
    if (actor->mailboxHead == NULL) {
        actor->isProcessing = false;
        return NULL_VAL;
    }
    
    ObjMessage* msg = actor->mailboxHead;
    actor->mailboxHead = msg->next;
    if (actor->mailboxHead == NULL) {
        actor->mailboxTail = NULL;
    }
    actor->mailboxCount--;
    
    Value payload = msg->payload;
    free(msg);
    return payload;
}

