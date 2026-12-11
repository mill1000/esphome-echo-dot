// Host implementation of the FreeRTOS ringbuf API shim (freertos/ringbuf.h): a
// zero-copy byte ring. xRingbufferReceiveUpTo() hands out a contiguous view
// into the caller-owned storage (bounded at the wrap point) and
// vRingbufferReturnItem() releases it. State is heap-allocated per ring and
// reached through the StaticRingbuffer_t handle.

#include <freertos/FreeRTOS.h>
#include <freertos/ringbuf.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>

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

extern "C" {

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

}  // extern "C"