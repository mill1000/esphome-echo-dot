// Host implementation of the FreeRTOS shim: event-group bit ops, vTaskDelay,
// vTaskSuspend (park-on-retire), and the esphome::StaticTask destructor.

#include "esphome/core/static_task.h"
#include "freertos/event_groups.h"
#include "freertos/ringbuf.h"
#include "freertos/queue.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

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

// --- Event groups --------------------------------------------------------
namespace {
struct EventGroup {
  std::mutex mu;
  std::condition_variable cv;
  uint32_t bits{0};
};
static inline EventGroup *eg_impl(EventGroupHandle_t h) { return static_cast<EventGroup *>(h); }
}  // namespace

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

// --- FreeRTOS ringbuf (zero-copy byte ring) -----------------------------
namespace {
struct RingbufImpl {
  std::mutex mu;
  std::condition_variable cv;
  uint8_t *storage = nullptr;  // Owned by the caller.
  size_t size = 0;
  size_t read_pos = 0;
  size_t write_pos = 0;
  size_t held_pos = 0;  // Start of the currently-held contiguous region.
  size_t held_size = 0;
  bool holding = false;
  // Explicit occupancy: (write_pos - read_pos) mod size cannot distinguish full from empty,
  // so an exactly-full ring would report empty and subsequent sends would overwrite unread
  // data. Real FreeRTOS tracks item metadata and does not have this ambiguity.
  size_t used = 0;
};
static inline RingbufImpl *rb_impl(RingbufHandle_t h) {
  auto *s = static_cast<StaticRingbuffer_t *>(h);
  return (s != nullptr) ? static_cast<RingbufImpl *>(s->impl) : nullptr;
}
}  // namespace

RingbufHandle_t xRingbufferCreateStatic(size_t xBufferSizeInBytes, BaseType_t xRingBufferSizeInBytes,
                                        uint8_t *pucStorageByteArea, StaticRingbuffer_t *pxStaticRingBuffer) {
  (void) xRingBufferSizeInBytes;
  if (pxStaticRingBuffer == nullptr || pucStorageByteArea == nullptr || xBufferSizeInBytes == 0)
    return nullptr;
  auto *impl = new RingbufImpl();
  impl->storage = pucStorageByteArea;
  impl->size = xBufferSizeInBytes;
  pxStaticRingBuffer->impl = impl;
  return pxStaticRingBuffer;
}

BaseType_t xRingbufferSend(RingbufHandle_t xRingbufHandle, const void *pvItemToQueue, size_t xDataSizeBytes,
                           TickType_t xBlockTimeForNoSpace) {
  auto *impl = rb_impl(xRingbufHandle);
  if (impl == nullptr || xDataSizeBytes > impl->size)
    return pdFALSE;
  std::unique_lock<std::mutex> lock(impl->mu);
  auto has_space = [impl, xDataSizeBytes]() { return impl->size - impl->used >= xDataSizeBytes; };
  if (xBlockTimeForNoSpace > 0) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(xBlockTimeForNoSpace);
    if (!impl->cv.wait_until(lock, deadline, has_space))
      return pdFALSE;
  } else if (!has_space()) {
    return pdFALSE;
  }
  const uint8_t *src = static_cast<const uint8_t *>(pvItemToQueue);
  size_t first = std::min(xDataSizeBytes, impl->size - impl->write_pos);
  std::memcpy(impl->storage + impl->write_pos, src, first);
  std::memcpy(impl->storage, src + first, xDataSizeBytes - first);
  impl->write_pos = (impl->write_pos + xDataSizeBytes) % impl->size;
  impl->used += xDataSizeBytes;
  impl->cv.notify_all();
  return pdPASS;
}

void *xRingbufferReceiveUpTo(RingbufHandle_t xRingbufHandle, size_t *pxDataSizeBytes, TickType_t xBlockTimeForNoData,
                             size_t xMaxDataSizeBytesToReceive) {
  auto *impl = rb_impl(xRingbufHandle);
  if (impl == nullptr)
    return nullptr;
  std::unique_lock<std::mutex> lock(impl->mu);
  auto has_data = [impl]() { return impl->used != 0; };
  if (xBlockTimeForNoData > 0) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(xBlockTimeForNoData);
    if (!impl->cv.wait_until(lock, deadline, has_data))
      return nullptr;
  } else if (!has_data()) {
    return nullptr;
  }
  size_t available = impl->used;
  size_t to_end = impl->size - impl->read_pos;
  size_t n = std::min({available, xMaxDataSizeBytesToReceive, to_end});
  impl->held_pos = impl->read_pos;
  impl->held_size = n;
  impl->holding = true;
  *pxDataSizeBytes = n;
  return impl->storage + impl->held_pos;
}

void vRingbufferReturnItem(RingbufHandle_t xRingbufHandle, const void *pvReturnedItem) {
  auto *impl = rb_impl(xRingbufHandle);
  if (impl == nullptr)
    return;
  std::lock_guard<std::mutex> lock(impl->mu);
  if (impl->holding && pvReturnedItem == impl->storage + impl->held_pos) {
    impl->read_pos = (impl->read_pos + impl->held_size) % impl->size;
    impl->used -= impl->held_size;
    impl->holding = false;
    impl->held_size = 0;
    impl->cv.notify_all();
  }
}

void vRingbufferDelete(RingbufHandle_t xRingbufHandle) {
  auto *s = static_cast<StaticRingbuffer_t *>(xRingbufHandle);
  if (s == nullptr || s->impl == nullptr)
    return;
  delete static_cast<RingbufImpl *>(s->impl);
  s->impl = nullptr;
}

BaseType_t xRingbufferGetCurFreeSize(RingbufHandle_t xRingbufHandle) {
  auto *impl = rb_impl(xRingbufHandle);
  if (impl == nullptr)
    return 0;
  std::lock_guard<std::mutex> lock(impl->mu);
  return (BaseType_t) (impl->size - impl->used);
}

void vRingbufferGetInfo(RingbufHandle_t xRingbufHandle, size_t *puxBufferSizeInBytes, size_t *puxFreeSizeInBytes,
                        UBaseType_t *puxItemsWaiting, size_t *puxSizeOfItem, UBaseType_t *puxNumberOfBytesWaiting) {
  auto *impl = rb_impl(xRingbufHandle);
  if (impl == nullptr)
    return;
  std::lock_guard<std::mutex> lock(impl->mu);
  size_t used = impl->used;
  if (puxBufferSizeInBytes)
    *puxBufferSizeInBytes = impl->size;
  if (puxFreeSizeInBytes)
    *puxFreeSizeInBytes = impl->size - used;
  if (puxItemsWaiting)
    *puxItemsWaiting = 0;
  if (puxSizeOfItem)
    *puxSizeOfItem = 0;
  if (puxNumberOfBytesWaiting)
    *puxNumberOfBytesWaiting = used;
}

// --- esphome::StaticTask destructor --------------------------------------
namespace esphome {
StaticTask::~StaticTask() { this->deallocate(); }
}  // namespace esphome

// --- FreeRTOS queue shim ---------------------------------------------------

struct ShimQueue {
  std::mutex mu;
  std::condition_variable cv;
  std::deque<std::vector<uint8_t>> items;
  size_t capacity;
  size_t item_size;
};

extern "C" {

QueueHandle_t xQueueCreate(UBaseType_t uxQueueLength, UBaseType_t uxItemSize) {
  auto *q = new ShimQueue{std::mutex{}, std::condition_variable{}, std::deque<std::vector<uint8_t>>{}, uxQueueLength,
                          uxItemSize};
  return q;
}

void xQueueReset(QueueHandle_t xQueue) {
  auto *q = static_cast<ShimQueue *>(xQueue);
  std::lock_guard<std::mutex> lock(q->mu);
  q->items.clear();
}

BaseType_t xQueueSend(QueueHandle_t xQueue, const void *pvItemToQueue, TickType_t xTicksToWait) {
  auto *q = static_cast<ShimQueue *>(xQueue);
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
  auto *q = static_cast<ShimQueue *>(xQueue);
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
  auto *q = static_cast<ShimQueue *>(xQueue);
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

void vQueueDelete(QueueHandle_t xQueue) {
  auto *q = static_cast<ShimQueue *>(xQueue);
  delete q;
}

}  // extern "C"
