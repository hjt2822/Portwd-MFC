#include "pf_dpapi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void roundtrip(const unsigned char *plain, size_t len, const char *label)
{
    char *b64 = NULL;
    unsigned char *back = NULL;
    size_t back_len = 0;

    if (pf_dpapi_protect(plain, len, &b64) != 0 || b64 == NULL) {
        printf("FAIL %s: protect\n", label);
        failures++;
        return;
    }
    if (len != 0 && memcmp(b64, plain, len) == 0) {
        printf("FAIL %s: protected blob equals plaintext\n", label);
        failures++;
    }
    if (pf_dpapi_unprotect(b64, &back, &back_len) != 0 || back == NULL) {
        printf("FAIL %s: unprotect\n", label);
        failures++;
        free(b64);
        return;
    }
    if (back_len != len || memcmp(back, plain, len) != 0) {
        printf("FAIL %s: mismatch (got %zu bytes, want %zu)\n", label, back_len, len);
        failures++;
    } else {
        printf("ok   %s\n", label);
    }

    pf_secure_zero(back, back_len);
    free(back);
    free(b64);
}

int main(void)
{
    static const unsigned char secret[] = "hunter2";
    static const unsigned char utf8[] = "\xE5\xAF\x86\xE7\xA0\x81-test"; /* 密码-test */
    unsigned char *out = NULL;
    size_t out_len = 0;
    char *b64 = NULL;

    roundtrip(secret, sizeof(secret) - 1, "ascii roundtrip");
    roundtrip(utf8, sizeof(utf8) - 1, "utf8 roundtrip");
    roundtrip((const unsigned char *)"", 0, "empty roundtrip");

    if (pf_dpapi_unprotect("not-base64!!", &out, &out_len) == 0) {
        printf("FAIL garbage accepted\n");
        failures++;
        free(out);
    } else {
        printf("ok   garbage rejected\n");
    }

    if (pf_dpapi_unprotect("aGVsbG8gd29ybGQ=", &out, &out_len) == 0) {
        printf("FAIL valid base64 but non-DPAPI blob accepted\n");
        failures++;
        free(out);
    } else {
        printf("ok   non-DPAPI blob rejected\n");
    }

    /* A blob must not decrypt after being flipped. */
    if (pf_dpapi_protect(secret, sizeof(secret) - 1, &b64) == 0 && b64 != NULL) {
        size_t n = strlen(b64);
        if (n > 8) {
            b64[n / 2] = (b64[n / 2] == 'A') ? 'B' : 'A';
            if (pf_dpapi_unprotect(b64, &out, &out_len) == 0) {
                printf("FAIL tampered blob accepted\n");
                failures++;
                free(out);
            } else {
                printf("ok   tampered blob rejected\n");
            }
        }
        free(b64);
    }

    if (failures) {
        printf("\n%d failure(s)\n", failures);
        return 1;
    }
    printf("\nall dpapi tests passed\n");
    return 0;
}