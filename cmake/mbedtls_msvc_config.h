/* mbedTLS additions for the MSVC build.
   libssh registers its Win32 mutex callbacks with mbedtls_threading_set_alt()
   from ssh_init(), so the alternate threading backend has to be compiled in. */
#ifndef PF_MBEDTLS_MSVC_CONFIG_H
#define PF_MBEDTLS_MSVC_CONFIG_H

#define MBEDTLS_THREADING_C
#define MBEDTLS_THREADING_ALT

#endif
