#ifndef PF_DPAPI_H
#define PF_DPAPI_H

#include <stddef.h>

/*
 * DPAPI wrappers for secrets stored in cfg.ini.
 *
 * Blobs are bound to the current Windows user and machine. A config file
 * copied to another machine will fail to decrypt; callers must treat that
 * as "password missing", never as plaintext.
 *
 * Protected output is Base64 so it survives an INI file.
 */

/* Returns 0 on success and a heap Base64 string in *out_b64. */
int pf_dpapi_protect(const void *in, size_t in_len, char **out_b64);

/* Returns 0 on success and a heap buffer in *out (NUL-terminated). */
int pf_dpapi_unprotect(const char *b64, unsigned char **out, size_t *out_len);

/* Best-effort wipe that the optimiser may not remove. */
void pf_secure_zero(void *p, size_t n);

#endif /* PF_DPAPI_H */