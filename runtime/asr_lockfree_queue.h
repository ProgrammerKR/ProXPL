#pragma once
#include <atomic>
#include <cstdint>
#include <memory>

// Bounded MPMC lock-free ring buffer using per-slot sequence numbers.
class ASRLockFreeQueue {
public:
    explicit ASRLockFreeQueue(size_t capacity);
    ~ASRLockFreeQueue();

    // Push a void* job. Returns false if queue full.
    bool push(void* item);

    // Pop a void* job. Returns nullptr if queue empty.
    void* pop();

private:
    struct Slot {
        std::atomic<uint64_t> seq;
        void* data;
    };

    const size_t cap;
    std::unique_ptr<Slot[]> slots;
    std::atomic<uint64_t> head; // consumer sequence
    std::atomic<uint64_t> tail; // producer sequence
};
