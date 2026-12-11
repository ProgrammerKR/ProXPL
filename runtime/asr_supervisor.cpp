#include "asr_lockfree_queue.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <thread>

static ASRLockFreeQueue* g_queue = nullptr;
static std::atomic<bool> g_running{false};
static std::mutex g_mu;
static std::thread g_worker;

void asr_supervisor_start(ASRLockFreeQueue* q) {
    if (!q) return;
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_running.load(std::memory_order_acquire)) return;
    g_queue = q;
    g_running.store(true, std::memory_order_release);
    g_worker = std::thread([](){
        using namespace std::chrono_literals;
        while (g_running.load(std::memory_order_acquire)) {
            void* job = g_queue ? g_queue->pop() : nullptr;
            if (job) {
                intptr_t v = reinterpret_cast<intptr_t>(job);
                std::cout << "[supervisor] handling job: " << v << "\n";
            } else {
                std::this_thread::sleep_for(1ms);
            }
        }
    });
}

void asr_supervisor_stop() {
    std::lock_guard<std::mutex> lock(g_mu);
    g_running.store(false, std::memory_order_release);
    if (g_worker.joinable()) {
        g_worker.join();
    }
    g_queue = nullptr;
}
