/* Bionic compatibility shims for the biscuit host build.
 *
 * The unit runs Android 7.1.2 (API 25). Its bionic lacks
 * pthread_getname_np (added in API 26), which ESPHome's host logger
 * (components/logger/logger.h) uses to prefix log lines with thread
 * names.
 *
 * This file defines the missing symbol inside the executable. The
 * dynamic linker resolves references to the executable's own symbol
 * table first, and the device's libc.so does not provide the symbol,
 * so the call binds to the definition below. No library to ship.
 *
 * pthread_setname_np already exists in this bionic; ESPHome's host
 * core uses it to name its worker threads, which is what /proc/.../comm
 * (read below) reports.
 */

#include "esphome/components/bionic_shims/bionic_shims.h"

#if defined(__ANDROID__) && __ANDROID_API__ < 26

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int pthread_getname_np(pthread_t thread, char *buf, size_t n) {
  (void) thread; /* the host logger always queries the current thread */
  if (n == 0) {
    errno = EINVAL;
    return -1;
  }
  char path[64];
  int len = snprintf(path, sizeof(path), "/proc/self/task/%d/comm", (int) gettid());
  if (len < 0 || (size_t) len >= sizeof(path)) {
    errno = EINVAL;
    return -1;
  }
  int fd = open(path, O_RDONLY);
  if (fd < 0) {
    return -1;
  }
  ssize_t got = read(fd, buf, n - 1);
  int saved_errno = errno;
  close(fd);
  if (got <= 0) {
    errno = saved_errno;
    return -1;
  }
  buf[got] = '\0';
  char *nl = strchr(buf, '\n'); /* comm is newline-terminated */
  if (nl != NULL) {
    *nl = '\0';
  }
  return 0;
}

#endif /* __ANDROID__ && __ANDROID_API__ < 26 */
