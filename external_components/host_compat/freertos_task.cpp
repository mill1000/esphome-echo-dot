// Host implementation of the FreeRTOS task API shim: vTaskDelay,
// vTaskSuspend/vTaskResume (park-on-retire), xTaskGetTickCount, and the
// esphome::StaticTask destructor.
//
// One TU per shim header (freertos_task.cpp / freertos_queue.cpp /
// freertos_events.cpp / freertos_ringbuf.cpp — see freertos_shim.cpp). Each
// keeps its implementation state file-local; nothing here is shared with the
// other shim TUs except through the public freertos/ headers.

#include "esphome/core/static_task.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

// --- vTaskSuspend / park coordination ------------------------------------
// Each shim task has a "retired" atomic (owned by its StaticTask, shared with
// the thread). The thread registers it thread-locally at start; vTaskSuspend
// (nullptr) parks the calling task until it is retired.
static thread_local std::atomic<bool> *tls_retired_ = nullptr;
static std::mutex parked_mu_;
static std::condition_variable parked_cv_;

void freertos_shim_set_current_retired(std::atomic<bool> *retired) { tls_retired_ = retired; }

void freertos_shim_signal_all_parked() {
  {
    std::lock_guard<std::mutex> lock(parked_mu_);
    parked_cv_.notify_all();
  }  // Release before the caller joins.
}

// --- Task API ------------------------------------------------------------
void vTaskDelay(TickType_t xTicksToDelay) { std::this_thread::sleep_for(std::chrono::milliseconds(xTicksToDelay)); }

void vTaskSuspend(TaskHandle_t xTaskToSuspend) {
  if (xTaskToSuspend != nullptr || tls_retired_ == nullptr)
    return;  // Only the current task, and only shim tasks.
  std::unique_lock<std::mutex> lock(parked_mu_);
  parked_cv_.wait(lock, [r = tls_retired_]() { return r->load(); });
}

void vTaskResume(TaskHandle_t xTaskToResume) {
  // A shim task parks only on retire (vTaskSuspend(nullptr)), so there is no
  // suspended-by-handle state to lift. The only caller path is OTA suspend/
  // resume, which this project does not use; wake parked waiters anyway so a
  // resume never deadlocks a condition-variable consumer.
  (void) xTaskToResume;
  freertos_shim_signal_all_parked();
}

TickType_t xTaskGetTickCount(void) {
  return (TickType_t) std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// --- esphome::StaticTask destructor --------------------------------------
namespace esphome {
StaticTask::~StaticTask() { this->deallocate(); }
}  // namespace esphome