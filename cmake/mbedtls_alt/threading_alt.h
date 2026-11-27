/* Alternate threading backend for mbedTLS (MBEDTLS_THREADING_ALT).
 *
 * mbedTLS includes "threading_alt.h" whenever MBEDTLS_THREADING_ALT is set
 * (see cmake/mbedtls_msvc_config.h) and expects the application to define
 * mbedtls_threading_mutex_t. libssh registers the Win32 callbacks from
 * src/threads/winlocks.c through mbedtls_threading_set_alt() in ssh_init();
 * those callbacks take a void ** that points at a heap-allocated
 * CRITICAL_SECTION, so the mutex type must be an opaque pointer.
 *
 * cmake/third_party_msvc.cmake copies this file into the extracted mbedTLS
 * include directory, next to mbedtls/threading.h.
 */
#ifndef PF_MBEDTLS_THREADING_ALT_H
#define PF_MBEDTLS_THREADING_ALT_H

typedef void *mbedtls_threading_mutex_t;

#endif /* PF_MBEDTLS_THREADING_ALT_H */
