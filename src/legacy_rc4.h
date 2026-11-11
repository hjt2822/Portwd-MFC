#ifndef PF_LEGACY_RC4_H
#define PF_LEGACY_RC4_H

#include <stddef.h>

/*
 * Legacy cfg.ini cipher.
 *
 * The Delphi original (uRC4.pas) runs plain RC4 over the ANSI bytes of the
 * password and stores the ciphertext as uppercase hex, two digits per byte.
 * The key is the uppercase form of a constant embedded in the binary:
 *
 *     ASDL2R4EUIBN6K3HZIYWEN92NLH243DF35KD8
 *
 * This is obfuscation, not encryption. It exists only so config files
 * written by the Delphi build can be imported once; new values are stored
 * with DPAPI.
 */

#define PF_LEGACY_RC4_KEY "ASDL2R4EUIBN6K3HZIYWEN92NLH243DF35KD8"

/* Raw RC4, caller owns both buffers. */
int pf_rc4(const unsigned char *key, size_t key_len,
           const unsigned char *in, size_t in_len,
           unsigned char *out);

/*
 * Decrypt a hex string produced by uRC4.pas.
 * Returns a NUL-terminated heap string, or NULL on malformed input.
 * Caller frees with free().
 */
char *pf_legacy_rc4_decrypt(const char *hex);

/*
 * Encrypt a NUL-terminated ASCII/UTF-8 string with the legacy key and
 * return uppercase hex. Caller frees with free().
 */
char *pf_legacy_rc4_encrypt(const char *plain);

#endif /* PF_LEGACY_RC4_H */