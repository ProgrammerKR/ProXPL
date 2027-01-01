#ifndef PROX_GC_H
#define PROX_GC_H

#include "common.h"
#include "value.h"
#include "vm.h"

#ifdef __cplusplus
extern "C" {
#endif

// Initialize GC state
void initGC(VM* vm);

// Free all objects (called at VM shutdown)
void freeObjects(VM* vm);

// Trigger a garbage collection cycle
void collectGarbage(VM* vm);

// Mark a generic object as reachable
void markObject(Obj* object);

// Mark a value as reachable
void markValue(Value value);

// GC root-marking hooks implemented by the scheduler and supervisor
// subsystems (src/runtime/scheduler.c, supervisor.c). The VM being
// collected is passed explicitly (upstream issue #39): markings go
// into that VM's gray stack via the collector's active-VM routing.
void markSchedulerRoots(VM* vm);
void markSupervisorRoots(VM* vm);

// Allocation wrapper that triggers GC if needed
void* reallocate(void* pointer, size_t oldSize, size_t newSize);

#ifdef __cplusplus
}
#endif

#endif // PROX_GC_H
