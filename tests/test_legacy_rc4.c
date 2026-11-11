#include "legacy_rc4.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void expect_str(const char *what, const char *got, const char *want)
{
    if (got == NULL || strcmp(got, want) != 0) {
        printf("FAIL %s: got=%s want=%s\n", what, got ? got : "(null)", want);
        failures++;
    } else {
        printf("ok   %s\n", what);
    }
}

static void expect_null(const char *what, char *got)
{
    if (got != NULL) {
        printf("FAIL %s: expected NULL, got %s\n", what, got);
        failures++;
        free(got);
    } else {
        printf("ok   %s\n", what);
    }
}

static void test_rc4_vector(void)
{
    static const unsigned char key[] = "Key";
    static const unsigned char in[] = "Plaintext";
    unsigned char out[sizeof(in) - 1];
    static const unsigned char want[9] = {
        0xBB, 0xF3, 0x16, 0xE8, 0xD9, 0x40, 0xAF, 0x0A, 0xD3
    };

    if (pf_rc4(key, 3, in, 9, out) != 0 || memcmp(out, want, 9) != 0) {
        printf("FAIL rc4 vector\n");
        failures++;
    } else {
        printf("ok   rc4 vector\n");
    }
}

static void test_roundtrip(const char *plain)
{
    char *hex = pf_legacy_rc4_encrypt(plain);
    char *back;
    char label[128];

    if (hex == NULL) {
        printf("FAIL encrypt(%s) returned NULL\n", plain);
        failures++;
        return;
    }
    back = pf_legacy_rc4_decrypt(hex);
    snprintf(label, sizeof(label), "roundtrip \"%s\"", plain);
    expect_str(label, back, plain);
    free(back);
    free(hex);
}

static void test_hex_is_uppercase_and_pairs(void)
{
    char *hex = pf_legacy_rc4_encrypt("abc");
    size_t i, n;

    if (hex == NULL) {
        printf("FAIL encrypt returned NULL\n");
        failures++;
        return;
    }
    n = strlen(hex);
    if (n != 6) {
        printf("FAIL hex length %zu != 6\n", n);
        failures++;
    }
    for (i = 0; i < n; i++) {
        if (!((hex[i] >= '0' && hex[i] <= '9') || (hex[i] >= 'A' && hex[i] <= 'F'))) {
            printf("FAIL hex char '%c' at %zu\n", hex[i], i);
            failures++;
            break;
        }
    }
    if (i == n)
        printf("ok   hex uppercase pairs\n");
    free(hex);
}

int main(void)
{
    test_rc4_vector();
    test_roundtrip("");
    test_roundtrip("hunter2");
    test_roundtrip("p@ssW0rd!with symbols ~`^");
    test_hex_is_uppercase_and_pairs();

    expect_null("odd-length hex rejected", pf_legacy_rc4_decrypt("ABC"));
    expect_null("non-hex rejected", pf_legacy_rc4_decrypt("ZZ"));
    {
        char *empty = pf_legacy_rc4_decrypt("");
        expect_str("empty hex -> empty string (Delphi behaviour)", empty, "");
        free(empty);
    }
    expect_null("NULL rejected", pf_legacy_rc4_decrypt(NULL));

    if (failures) {
        printf("\n%d failure(s)\n", failures);
        return 1;
    }
    printf("\nall legacy_rc4 tests passed\n");
    return 0;
}