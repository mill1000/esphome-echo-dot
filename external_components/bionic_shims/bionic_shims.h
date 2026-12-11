/* Declaration side of the bionic compatibility shims.
 *
 * ESPHome's host logger (components/logger/logger.h) calls
 * pthread_getname_np unconditionally. On bionic below API 26 the
 * function does not exist, so neither the declaration nor the symbol
 * is available. This header declares it and is force-included into
 * every translation unit via the `esphome.build_flags`
 * `-include` entry in dot.yaml; the definition lives in
 * bionic_shims.c, which the writer compiles from this component's
 * directory.
 */

#pragma once

#if defined(__ANDROID__) && __ANDROID_API__ < 26

#include <pthread.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

int pthread_getname_np(pthread_t thread, char *buf, size_t n);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* __ANDROID__ && __ANDROID_API__ < 26 */
