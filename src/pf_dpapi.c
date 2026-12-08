#include "pf_dpapi.h"

#include <windows.h>
#include <dpapi.h>
#include <stdlib.h>
#include <string.h>

static const char k_entropy[] = "PortForwardNative/v2";

static const char b64_alphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* 功能：把二进制数据编码为以 NUL 结尾的 Base64 字符串，返回堆分配结果。 */
static char *b64_encode(const unsigned char *in, size_t len)
{
    size_t out_len = ((len + 2) / 3) * 4;
    char *out = malloc(out_len + 1);
    size_t i, o = 0;

    if (out == NULL)
        return NULL;

    for (i = 0; i < len; i += 3) {
        unsigned int v = (unsigned int)in[i] << 16;
        if (i + 1 < len)
            v |= (unsigned int)in[i + 1] << 8;
        if (i + 2 < len)
            v |= in[i + 2];

        out[o++] = b64_alphabet[(v >> 18) & 0x3F];
        out[o++] = b64_alphabet[(v >> 12) & 0x3F];
        out[o++] = (i + 1 < len) ? b64_alphabet[(v >> 6) & 0x3F] : '=';
        out[o++] = (i + 2 < len) ? b64_alphabet[v & 0x3F] : '=';
    }
    out[o] = '\0';
    return out;
}

/* 功能：把单个 Base64 字符转为数值，非法字符返回 -1。 */
static int b64_value(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

/* 功能：把 Base64 字符串解码为二进制数据，返回堆分配缓冲区并输出长度。 */
static unsigned char *b64_decode(const char *in, size_t *out_len)
{
    size_t len = strlen(in), i, o = 0;
    unsigned char *out;

    if (len == 0 || (len & 3) != 0)
        return NULL;

    out = malloc(len / 4 * 3 + 1);
    if (out == NULL)
        return NULL;

    for (i = 0; i < len; i += 4) {
        int a = b64_value(in[i]);
        int b = b64_value(in[i + 1]);
        int c = in[i + 2] == '=' ? -2 : b64_value(in[i + 2]);
        int d = in[i + 3] == '=' ? -2 : b64_value(in[i + 3]);
        unsigned int v;

        if (a < 0 || b < 0 || c == -1 || d == -1) {
            free(out);
            return NULL;
        }
        v = ((unsigned int)a << 18) | ((unsigned int)b << 12);
        if (c >= 0)
            v |= (unsigned int)c << 6;
        if (d >= 0)
            v |= (unsigned int)d;

        out[o++] = (unsigned char)(v >> 16);
        if (c >= 0)
            out[o++] = (unsigned char)(v >> 8);
        if (d >= 0)
            out[o++] = (unsigned char)v;

        if ((c < 0 || d < 0) && i + 4 != len) {
            free(out);
            return NULL;
        }
    }
    out[o] = '\0';
    *out_len = o;
    return out;
}

/* 功能：用 DPAPI 加密数据（绑定当前用户/机器）并输出 Base64 文本；成功返回 0。 */
int pf_dpapi_protect(const void *in, size_t in_len, char **out_b64)
{
    DATA_BLOB data_in, entropy, data_out;
    char *b64;
    int rc = -1;

    if (out_b64 == NULL)
        return -1;
    *out_b64 = NULL;

    data_in.pbData = (BYTE *)(uintptr_t)in;
    data_in.cbData = (DWORD)in_len;
    entropy.pbData = (BYTE *)(uintptr_t)k_entropy;
    entropy.cbData = (DWORD)(sizeof(k_entropy) - 1);

    if (!CryptProtectData(&data_in, L"PortForward", &entropy, NULL, NULL,
                          CRYPTPROTECT_UI_FORBIDDEN, &data_out))
        return -1;

    b64 = b64_encode(data_out.pbData, data_out.cbData);
    if (b64 != NULL) {
        *out_b64 = b64;
        rc = 0;
    }

    pf_secure_zero(data_out.pbData, data_out.cbData);
    LocalFree(data_out.pbData);
    return rc;
}

/* 功能：把 Base64 文本解码并用 DPAPI 解密，返回堆分配的明文缓冲区；成功返回 0。 */
int pf_dpapi_unprotect(const char *b64, unsigned char **out, size_t *out_len)
{
    unsigned char *raw;
    size_t raw_len = 0;
    DATA_BLOB data_in, entropy, data_out;
    int rc = -1;

    if (b64 == NULL || out == NULL || out_len == NULL)
        return -1;
    *out = NULL;
    *out_len = 0;

    raw = b64_decode(b64, &raw_len);
    if (raw == NULL || raw_len == 0) {
        free(raw);
        return -1;
    }

    data_in.pbData = raw;
    data_in.cbData = (DWORD)raw_len;
    entropy.pbData = (BYTE *)(uintptr_t)k_entropy;
    entropy.cbData = (DWORD)(sizeof(k_entropy) - 1);

    if (CryptUnprotectData(&data_in, NULL, &entropy, NULL, NULL,
                           CRYPTPROTECT_UI_FORBIDDEN, &data_out)) {
        unsigned char *copy = malloc((size_t)data_out.cbData + 1);
        if (copy != NULL) {
            memcpy(copy, data_out.pbData, data_out.cbData);
            copy[data_out.cbData] = '\0';
            *out = copy;
            *out_len = data_out.cbData;
            rc = 0;
        }
        pf_secure_zero(data_out.pbData, data_out.cbData);
        LocalFree(data_out.pbData);
    }

    pf_secure_zero(raw, raw_len);
    free(raw);
    return rc;
}

/* 功能：用 SecureZeroMemory 擦除敏感内存，避免被编译器优化掉。 */
void pf_secure_zero(void *p, size_t n)
{
    if (p != NULL && n != 0)
        SecureZeroMemory(p, n);
}