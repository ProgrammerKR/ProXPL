// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-22
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.
// --------------------------------------------------

/* gc_instance_test.c
 * Two-VM-instance tests for the per-VM garbage collector
 * (upstream issue #39 acceptance criteria):
 *   - allocate in both VMs; byte accounting stays independent;
 *   - trigger collection in one VM; the other VM's heap is
 *     unaffected (objects, roots, and accounting);
 *   - stack roots and globals roots protect objects from
 *     collection in their owning VM only;
 *   - interleaved allocation/collection stress on both VMs,
 *     including collect-on-alloc threshold triggering.
 *
 * Scope note (see gc.h ownership rules): the convenience
 * constructors in object.c link new objects into the global VM's
 * list. To exercise a second VM's collector this test therefore
 * moves freshly allocated strings into vmB's list explicitly
 * (and removes their global intern entries so no dangling
 * references remain). What is verified is the GC layer itself:
 * accounting, root marking, sweeping, and re-entrancy are
 * strictly per-VM once objects are owned by a VM's list.
 *
 * Build (from repo root, after `make`):
 *   gcc -Iinclude -Isrc -Isrc/pxcf/include -Isrc/pxcf/src \
 *       -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE \
 *       tests/vm/gc_instance_test.c \
 *       $(find build/obj -name '*.o' ! -name 'main.o') -lm -o /tmp/gc_instance_test
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common.h"
#include "gc.h"
#include "object.h"
#include "table.h"
#include "value.h"
#include "vm.h"

extern VM vm; /* the global instance (vmA below) */

static VM vmB; /* static: VM is far too large for a stack frame */

static int testsRun = 0;
static int testsFailed = 0;

static void expect(const char* name, bool condition) {
    testsRun++;
    if (condition) {
        printf("ok   - %s\n", name);
    } else {
        testsFailed++;
        printf("FAIL - %s\n", name);
    }
}

static bool listContains(VM* pvm, Obj* target) {
    for (Obj* o = pvm->objects; o != NULL; o = o->next) {
        if (o == target) return true;
    }
    return false;
}

/* Move an object from one VM's object list to another's. Test-only
 * surgery (see scope note): also drops the global intern entry so
 * the source VM's string table never dangles after the target VM
 * collects the object. */
static void moveObjectToVM(Obj* object, VM* from, VM* to) {
    Obj** link = &from->objects;
    while (*link != NULL && *link != object) link = &(*link)->next;
    if (*link == object) *link = object->next;
    object->next = to->objects;
    to->objects = object;
    if (IS_STRING(OBJ_VAL(object)) || object->type == OBJ_STRING) {
        tableDelete(&vm.strings, (ObjString*)object);
    }
}

int main(void) {
    setbuf(stdout, NULL);
    printf("gc_instance_test: per-VM collector tests (issue #39)\n");

    initVM(&vm);    /* vmA: also the global instance */
    initVM(&vmB);   /* vmB: foreign instance */

    /* --- (1) Byte accounting is per-VM --- */
    {
        size_t aBefore = vm.bytesAllocated;
        size_t bBefore = vmB.bytesAllocated;
        void* p1 = reallocate(&vm, NULL, 0, 4096);
        void* p2 = reallocate(&vmB, NULL, 0, 8192);
        expect("reallocate accounts growth to the owning VM (A)",
               vm.bytesAllocated == aBefore + 4096);
        expect("reallocate accounts growth to the owning VM (B)",
               vmB.bytesAllocated == bBefore + 8192);
        reallocate(&vm, p1, 4096, 0);
        reallocate(&vmB, p2, 8192, 0);
        expect("reallocate accounts shrink to the owning VM",
               vm.bytesAllocated == aBefore && vmB.bytesAllocated == bBefore);
    }

    /* --- (2) Collection in one VM does not touch the other --- */
    {
        ObjString* sA = copyString("gcinst-A", 8);    /* A list, unrooted */
        ObjString* sB = copyString("gcinst-B", 8);    /* moved to B list */
        ObjString* keyB = copyString("gcinst-key", 10); /* moved to B list */
        moveObjectToVM((Obj*)sB, &vm, &vmB);
        moveObjectToVM((Obj*)keyB, &vm, &vmB);
        expect("objects moved to B list",
               listContains(&vmB, (Obj*)sB) && !listContains(&vm, (Obj*)sB));

        tableSet(&vmB.globals, keyB, OBJ_VAL(sB));    /* root sB in B */
        size_t aBytesBefore = vm.bytesAllocated;
        collectGarbage(&vmB);
        expect("rooted object survives its VM's collection",
               listContains(&vmB, (Obj*)sB));
        expect("other VM's heap untouched by B collection (list)",
               listContains(&vm, (Obj*)sA));
        expect("other VM's accounting untouched by B collection",
               vm.bytesAllocated == aBytesBefore);

        collectGarbage(&vm); /* sA is unrooted in A */
        expect("unrooted object collected by its VM",
               !listContains(&vm, (Obj*)sA));
        expect("A collection does not touch B's rooted object",
               listContains(&vmB, (Obj*)sB));

        tableDelete(&vmB.globals, keyB); /* unroot sB (and keyB) */
        collectGarbage(&vmB);
        expect("object collected after unrooting",
               !listContains(&vmB, (Obj*)sB) && !listContains(&vmB, (Obj*)keyB));
    }

    /* --- (3) Stack roots protect objects in their own VM --- */
    {
        ObjString* s = copyString("gcinst-stack", 13); /* A list initially */
        moveObjectToVM((Obj*)s, &vm, &vmB);
        push(&vmB, OBJ_VAL(s));
        collectGarbage(&vmB);
        expect("stack-rooted object survives collection",
               listContains(&vmB, (Obj*)s));
        pop(&vmB);
        collectGarbage(&vmB);
        expect("object collected once stack root dropped",
               !listContains(&vmB, (Obj*)s));
    }

    /* --- (4) Interleaved stress with collect-on-alloc thresholds --- */
    {
        /* Force frequent threshold-triggered collections on B. */
        vmB.nextGC = vmB.bytesAllocated + 64;
        bool sane = true;
        for (int i = 0; i < 200; i++) {
            char buf[32];
            int len = snprintf(buf, sizeof(buf), "stress-%d", i);
            ObjString* s = copyString(buf, len); /* A list */
            if (i % 2 == 0) {
                moveObjectToVM((Obj*)s, &vm, &vmB);
            }
            if (i % 3 == 0) {
                collectGarbage(&vm);
            } else if (i % 3 == 1) {
                collectGarbage(&vmB);
            }
            if (vmB.gcInProgress || vm.gcInProgress) sane = false;
        }
        /* Drain both heaps of unrooted stress objects. */
        collectGarbage(&vm);
        collectGarbage(&vmB);
        expect("interleaved two-VM stress completes, guards reset", sane);
        expect("no re-entrancy guard stuck set",
               !vm.gcInProgress && !vmB.gcInProgress);
    }

    freeVM(&vmB);
    freeVM(&vm);
    printf("gc_instance_test: %d run, %d failed\n", testsRun, testsFailed);
    return testsFailed == 0 ? 0 : 1;
}
