#include "asr_lockfree_queue.h"
#include <thread>

ASRLockFreeQueue::ASRLockFreeQueue(size_t capacity)
    : cap((capacity < 2) ? 2 : capacity),
      slots(new Slot[cap]),
      head(0),
      tail(0) {
    for (size_t i = 0; i < cap; ++i) {
        slots[i].seq.store(static_cast<uint64_t>(i), std::memory_order_relaxed);
        slots[i].data = nullptr;
    }
}

ASRLockFreeQueue::~ASRLockFreeQueue() = default;

bool ASRLockFreeQueue::push(void* item) {
    uint64_t pos = tail.load(std::memory_order_relaxed);
    for (;;) {
        Slot& slot = slots[static_cast<size_t>(pos % cap)];
        uint64_t seq = slot.seq.load(std::memory_order_acquire);
        int64_t diff = static_cast<int64_t>(seq) - static_cast<int64_t>(pos);
        if (diff == 0) {
            if (tail.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed)) {
                slot.data = item;
                slot.seq.store(pos + 1, std::memory_order_release);
                return true;
            }
        } else if (diff < 0) {
            return false; // full
        } else {
            pos = tail.load(std::memory_order_relaxed);
            std::this_thread::yield();
        }
    }
}

void* ASRLockFreeQueue::pop() {
    uint64_t pos = head.load(std::memory_order_relaxed);
    for (;;) {
        Slot& slot = slots[static_cast<size_t>(pos % cap)];
        uint64_t seq = slot.seq.load(std::memory_order_acquire);
        int64_t diff = static_cast<int64_t>(seq) - static_cast<int64_t>(pos + 1);
        if (diff == 0) {
            if (head.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed)) {
                void* item = slot.data;
                slot.data = nullptr;
                slot.seq.store(pos + cap, std::memory_order_release);
                return item;
            }
        } else if (diff < 0) {
            return nullptr; // empty
        } else {
            pos = head.load(std::memory_order_relaxed);
            std::this_thread::yield();
        }
    }
}
