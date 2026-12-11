/* Bionic compatibility: declares pthread_getname_np
 *
 * Thread names are real: the host core names its worker threads with
 * pthread_setname_np, which bionic_compat.c reads back from /proc.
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
}
#endif

#endif /* __ANDROID__ && __ANDROID_API__ < 26 */
