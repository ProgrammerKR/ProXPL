// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

#ifndef PROX_MEMORY_H
#define PROX_MEMORY_H

#include "common.h"

// --- Missing Macros Added Below ---

// Allocates memory for a specific type and count. The VM whose
// heap is charged comes first (per-VM GC accounting, issue #39):
// pass the caller's VM* (`pvm`) or `&vm` for the global instance.
#define ALLOCATE(pvm, type, count) \
    (type*)reallocate((pvm), NULL, 0, sizeof(type) * (count))

// Frees memory for a specific single pointer
#define FREE(pvm, type, pointer) reallocate((pvm), (pointer), sizeof(type), 0)

// ----------------------------------

#define GROW_CAPACITY(capacity) ((capacity) < 8 ? 8 : (capacity) * 2)

#define GROW_ARRAY(pvm, type, pointer, oldCount, newCount)                     \
  (type *)reallocate((pvm), (pointer), sizeof(type) * (oldCount),              \
                     sizeof(type) * (newCount))

#define FREE_ARRAY(pvm, type, pointer, oldCount)                               \
  reallocate((pvm), (pointer), sizeof(type) * (oldCount), 0)

// Forward declaration; the canonical declaration is in gc.h.
struct VM;
void *reallocate(struct VM *pvm, void *pointer, size_t oldSize, size_t newSize);

#endif

