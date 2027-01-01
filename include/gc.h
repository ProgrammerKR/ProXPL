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

// Allocation, marking, and collection are strictly per-VM
// (upstream issue #39): every entry point takes the VM whose
// heap is involved. Ownership rules:
//   - reallocate(pvm, ...) accounts bytes to pvm and may trigger
//     pvm's collector; allocations made for a VM must pass it.
//   - markObject/markValue(pvm, ...) push onto pvm's gray stack;
//     root marking (markRoots, scheduler/supervisor/compiler
//     hooks) always targets the VM being collected.
//   - collectGarbage(pvm) sweeps only pvm's object list and
//     string table; other VMs are unaffected.
//   - Residual global coupling, documented rather than hidden:
//     the convenience constructors in object.c (newString,
//     newList, ...) link objects into the global `vm`'s object
//     list, and chunk buffers (chunk.c) account to the global
//     VM. Single-VM runtimes (the CLI; sequential test VMs) are
//     exact; multi-VM embedders must allocate GC-tracked memory
//     via reallocate(pvm, ...) directly for the foreign VM.
//     Threading VM* through every constructor/native is tracked
//     as follow-up work on issue #39.

// Mark a generic object reachable in pvm's collector
void markObject(VM* pvm, Obj* object);

// Mark a value reachable in pvm's collector
void markValue(VM* pvm, Value value);

// GC root-marking hooks implemented by the scheduler and supervisor
// subsystems (src/runtime/scheduler.c, supervisor.c). The VM being
// collected is passed explicitly (upstream issue #39): markings go
// into that VM's gray stack.
void markSchedulerRoots(VM* vm);
void markSupervisorRoots(VM* vm);

// Allocation wrapper that triggers GC if needed (per-VM, issue #39)
void* reallocate(VM* pvm, void* pointer, size_t oldSize, size_t newSize);

#ifdef __cplusplus
}
#endif

#endif // PROX_GC_H
