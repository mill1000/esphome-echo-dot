// Host implementation of the FreeRTOS queue API shim (freertos/queue.h):
// xQueueCreate/Reset/Send/Peek/Receive/Delete over a std::deque of fixed-size
// items, guarded by a std::mutex + std::condition_variable.

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

namespace {
struct ShimQueue {
  std::mutex mu;
  std::condition_variable cv;
  std::deque<std::vector<uint8_t>> items;
  size_t capacity;
  size_t item_size;
};
static inline ShimQueue *q_impl(QueueHandle_t h) { return static_cast<ShimQueue *>(h); }
}  // namespace

extern "C" {

QueueHandle_t xQueueCreate(UBaseType_t uxQueueLength, UBaseType_t uxItemSize) {
  return new ShimQueue{std::mutex{}, std::condition_variable{}, std::deque<std::vector<uint8_t>>{}, uxQueueLength,
                       uxItemSize};
}

void xQueueReset(QueueHandle_t xQueue) {
  auto *q = q_impl(xQueue);
  std::lock_guard<std::mutex> lock(q->mu);
  q->items.clear();
}

BaseType_t xQueueSend(QueueHandle_t xQueue, const void *pvItemToQueue, TickType_t xTicksToWait) {
  auto *q = q_impl(xQueue);
  std::unique_lock<std::mutex> lock(q->mu);
  if (xTicksToWait == portMAX_DELAY) {
    q->cv.wait(lock, [&] { return q->items.size() < q->capacity; });
  } else if (xTicksToWait > 0) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(xTicksToWait);
    if (!q->cv.wait_until(lock, deadline, [&] { return q->items.size() < q->capacity; }))
      return pdFALSE;
  } else if (q->items.size() >= q->capacity) {
    return pdFALSE;
  }
  const auto *src = static_cast<const uint8_t *>(pvItemToQueue);
  q->items.emplace_back(src, src + q->item_size);
  lock.unlock();
  q->cv.notify_one();
  return pdTRUE;
}

BaseType_t xQueuePeek(QueueHandle_t xQueue, void *pvBuffer, TickType_t xTicksToWait) {
  auto *q = q_impl(xQueue);
  std::unique_lock<std::mutex> lock(q->mu);
  if (xTicksToWait == portMAX_DELAY) {
    q->cv.wait(lock, [&] { return !q->items.empty(); });
  } else if (xTicksToWait > 0) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(xTicksToWait);
    if (!q->cv.wait_until(lock, deadline, [&] { return !q->items.empty(); }))
      return pdFALSE;
  } else if (q->items.empty()) {
    return pdFALSE;
  }
  std::copy_n(q->items.front().data(), q->item_size, static_cast<uint8_t *>(pvBuffer));
  return pdTRUE;
}

BaseType_t xQueueReceive(QueueHandle_t xQueue, void *pvBuffer, TickType_t xTicksToWait) {
  auto *q = q_impl(xQueue);
  std::unique_lock<std::mutex> lock(q->mu);
  if (xTicksToWait == portMAX_DELAY) {
    q->cv.wait(lock, [&] { return !q->items.empty(); });
  } else if (xTicksToWait > 0) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(xTicksToWait);
    if (!q->cv.wait_until(lock, deadline, [&] { return !q->items.empty(); }))
      return pdFALSE;
  } else if (q->items.empty()) {
    return pdFALSE;
  }
  std::copy_n(q->items.front().data(), q->item_size, static_cast<uint8_t *>(pvBuffer));
  q->items.pop_front();
  lock.unlock();
  q->cv.notify_one();
  return pdTRUE;
}

void vQueueDelete(QueueHandle_t xQueue) { delete q_impl(xQueue); }

}  // extern "C"