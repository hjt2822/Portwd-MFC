#include "legacy_rc4.h"

#include <stdlib.h>
#include <string.h>

int pf_rc4(const unsigned char *key, size_t key_len,
           const unsigned char *in, size_t in_len,
           unsigned char *out)
{
    unsigned char s[256];
    unsigned int i, j = 0, x;
    size_t n;

    if (key == NULL || key_len == 0)
        return -1;
    if (in_len != 0 && (in == NULL || out == NULL))
        return -1;

    for (i = 0; i < 256; i++)
        s[i] = (unsigned char)i;

    for (i = 0; i < 256; i++) {
        j = (j + s[i] + key[i % key_len]) & 0xFF;
        x = s[i];
        s[i] = s[j];
        s[j] = (unsigned char)x;
    }

    i = 0;
    j = 0;
    for (n = 0; n < in_len; n++) {
        unsigned int t;
        i = (i + 1) & 0xFF;
        j = (j + s[i]) & 0xFF;
        x = s[i];
        s[i] = s[j];
        s[j] = (unsigned char)x;
        t = (s[i] + s[j]) & 0xFF;
        out[n] = (unsigned char)(in[n] ^ s[t]);
    }

    memset(s, 0, sizeof(s));
    return 0;
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

char *pf_legacy_rc4_decrypt(const char *hex)
{
    size_t len, i;
    unsigned char *cipher, *plain;
    char *result;

    if (hex == NULL)
        return NULL;

    len = strlen(hex);
    if ((len & 1) != 0)
        return NULL;
    if (len == 0) {
        /* Delphi's Decrypt returns '' for empty input; keep that behaviour
         * so an empty password in cfg.ini migrates as an empty password. */
        result = malloc(1);
        if (result != NULL)
            result[0] = '\0';
        return result;
    }

    cipher = malloc(len / 2);
    plain = malloc(len / 2 + 1);
    if (cipher == NULL || plain == NULL) {
        free(cipher);
        free(plain);
        return NULL;
    }

    for (i = 0; i < len / 2; i++) {
        int hi = hex_val(hex[i * 2]);
        int lo = hex_val(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            free(cipher);
            free(plain);
            return NULL;
        }
        cipher[i] = (unsigned char)((hi << 4) | lo);
    }

    if (pf_rc4((const unsigned char *)PF_LEGACY_RC4_KEY,
               strlen(PF_LEGACY_RC4_KEY), cipher, len / 2, plain) != 0) {
        free(cipher);
        free(plain);
        return NULL;
    }
    free(cipher);

    plain[len / 2] = '\0';
    result = (char *)plain;
    return result;
}

char *pf_legacy_rc4_encrypt(const char *plain)
{
    static const char digits[] = "0123456789ABCDEF";
    size_t len, i;
    unsigned char *cipher;
    char *hex;

    if (plain == NULL)
        return NULL;

    len = strlen(plain);
    cipher = malloc(len ? len : 1);
    hex = malloc(len * 2 + 1);
    if (cipher == NULL || hex == NULL) {
        free(cipher);
        free(hex);
        return NULL;
    }

    if (pf_rc4((const unsigned char *)PF_LEGACY_RC4_KEY,
               strlen(PF_LEGACY_RC4_KEY),
               (const unsigned char *)plain, len, cipher) != 0) {
        free(cipher);
        free(hex);
        return NULL;
    }

    for (i = 0; i < len; i++) {
        hex[i * 2] = digits[cipher[i] >> 4];
        hex[i * 2 + 1] = digits[cipher[i] & 0x0F];
    }
    hex[len * 2] = '\0';

    free(cipher);
    return hex;
}