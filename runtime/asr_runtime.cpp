// asr_runtime.cpp -- minimal sketch of implementation concepts
// NOTE: this is an illustrative sketch, not production code.

#include "asr_runtime.h"
#include <mutex>
#include <vector>

struct HandlerEntry { uint64_t type_id; asr_handler_fn fn; };
static std::vector<HandlerEntry> g_handlers;
static std::mutex g_handlers_mu;

void asr_register_handler(uint64_t type_id, asr_handler_fn handler) {
  if (!handler) return;
  std::lock_guard<std::mutex> lock(g_handlers_mu);
  g_handlers.push_back({type_id, handler});
}

void asr_checkpoint(void* thread_state) {
  (void)thread_state;
}

void asr_report_anomaly(uint32_t code, void* data) {
  std::lock_guard<std::mutex> lock(g_handlers_mu);
  for (const auto& entry : g_handlers) {
    if (entry.type_id == static_cast<uint64_t>(code) && entry.fn) {
      entry.fn(data, nullptr);
    }
  }
}

// Supervisor thread and lock-free queue omitted for brevity
