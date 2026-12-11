#pragma once
// Host implementation of ESPHome's FreeRTOS static-task wrapper
// (esphome/core/static_task.h, which is USE_ESP32-only). A "task" is a
// std::thread; the task parks itself via vTaskSuspend(nullptr) (a wait on its
// per-task "retired" flag) and is retired + joined by deallocate().

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

// FreeRTOS-shim helpers (global namespace; defined in freertos_shim.cpp).
// set_current_retired registers this task's "retired" flag (for vTaskSuspend);
// signal_all_parked wakes parked tasks so a retiring deallocate() can join them.
void freertos_shim_set_current_retired(std::atomic<bool> *retired);
void freertos_shim_signal_all_parked();

namespace esphome {

class StaticTask {
 public:
  StaticTask() = default;
  StaticTask(const StaticTask &) = delete;
  StaticTask &operator=(const StaticTask &) = delete;
  StaticTask(StaticTask &&) = delete;
  StaticTask &operator=(StaticTask &&) = delete;
  ~StaticTask();

  bool is_created() const { return this->thread_ != nullptr; }
  TaskHandle_t get_handle() const { return this->thread_.get(); }

  bool create(TaskFunction_t fn, const char *name, uint32_t stack_size, void *param, UBaseType_t priority,
              bool use_psram, BaseType_t core_id = tskNO_AFFINITY) {
    (void) name;
    (void) stack_size;
    (void) priority;
    (void) use_psram;
    (void) core_id;
    if (this->thread_ != nullptr)
      return false;  // Already created.
    this->retired_ = std::make_shared<std::atomic<bool>>(false);
    auto *retired = this->retired_.get();
    this->thread_ = std::make_unique<std::thread>([fn, param, retired]() {
      freertos_shim_set_current_retired(retired);  // Registers `retired` for vTaskSuspend.
      fn(param);
    });
    return true;
  }

  // No-op on host: the task parks itself and is retired by deallocate().
  bool destroy() { return true; }

  bool deallocate() {
    if (this->thread_ == nullptr)
      return true;
    if (this->retired_ != nullptr)
      this->retired_->store(true);
    freertos_shim_signal_all_parked();  // Wake the parked task so it can exit.
    if (this->thread_->joinable())
      this->thread_->join();
    this->thread_.reset();
    this->retired_.reset();
    return true;
  }

 protected:
  std::unique_ptr<std::thread> thread_;
  std::shared_ptr<std::atomic<bool>> retired_;
};

}  // namespace esphome
