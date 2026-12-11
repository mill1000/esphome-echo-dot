// Host implementation of the FreeRTOS event-group API shim
// (freertos/event_groups.h): xEventGroup* bit ops, including the timeout and
// clear-on-exit waits, over a bitset + std::condition_variable.

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>

namespace {
struct EventGroup {
  std::mutex mu;
  std::condition_variable cv;
  uint32_t bits{0};
};
static inline EventGroup *eg_impl(EventGroupHandle_t h) { return static_cast<EventGroup *>(h); }
}  // namespace

extern "C" {

EventGroupHandle_t xEventGroupCreate(void) { return new EventGroup(); }

EventBits_t xEventGroupGetBits(EventGroupHandle_t xEventGroup) {
  std::lock_guard<std::mutex> lock(eg_impl(xEventGroup)->mu);
  return eg_impl(xEventGroup)->bits;
}

EventBits_t xEventGroupSetBits(EventGroupHandle_t xEventGroup, EventBits_t xBitsToSet) {
  auto *eg = eg_impl(xEventGroup);
  {
    std::lock_guard<std::mutex> lock(eg->mu);
    eg->bits |= xBitsToSet;
  }
  eg->cv.notify_all();
  return xEventGroupGetBits(xEventGroup);
}

EventBits_t xEventGroupClearBits(EventGroupHandle_t xEventGroup, EventBits_t xBitsToClear) {
  auto *eg = eg_impl(xEventGroup);
  std::lock_guard<std::mutex> lock(eg->mu);
  eg->bits &= ~xBitsToClear;
  return eg->bits;
}

EventBits_t xEventGroupWaitBits(EventGroupHandle_t xEventGroup, EventBits_t xBitsToWaitFor, BaseType_t xClearOnExit,
                                BaseType_t xWaitForAllBits, TickType_t xTicksToWait) {
  auto *eg = eg_impl(xEventGroup);
  std::unique_lock<std::mutex> lock(eg->mu);
  auto predicate = [eg, xBitsToWaitFor, xWaitForAllBits]() {
    return xWaitForAllBits ? (eg->bits & xBitsToWaitFor) == xBitsToWaitFor : (eg->bits & xBitsToWaitFor) != 0;
  };
  if (xTicksToWait == portMAX_DELAY) {
    eg->cv.wait(lock, predicate);
  } else if (xTicksToWait > 0) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(xTicksToWait);
    eg->cv.wait_until(lock, deadline, predicate);
  }
  EventBits_t bits = eg->bits;
  if (xClearOnExit && predicate())
    eg->bits &= ~xBitsToWaitFor;
  return bits;
}

}  // extern "C"