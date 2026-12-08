/* cq_fmt.c - see cq_fmt.h. */
#include "cq_fmt.h"

#include <stdint.h>

static int put(char *out, size_t cap, size_t *len, unsigned byte)
{
    static const char hex[] = "0123456789ABCDEF";
    if (byte >= 0x21u && byte <= 0x7Eu && byte != '%') {
        if (*len + 1u >= cap) {
            return -1;
        }
        out[(*len)++] = (char)byte;
        return 0;
    }
    if (*len + 3u >= cap) {
        return -1;
    }
    out[(*len)++] = '%';
    out[(*len)++] = hex[(byte >> 4) & 0xFu];
    out[(*len)++] = hex[byte & 0xFu];
    return 0;
}

int cq_pct_encode_utf16(const wchar_t *in, char *out, size_t cap)
{
    size_t len = 0u, i = 0u;
    if (in == NULL || out == NULL || cap == 0u) {
        return -1;
    }
    while (in[i] != 0) {
        uint32_t cp = (uint32_t)(uint16_t)in[i++];
        int rc = 0;
        if (cp >= 0xD800u && cp <= 0xDBFFu) {
            uint32_t lo = (uint32_t)(uint16_t)in[i];
            if (lo < 0xDC00u || lo > 0xDFFFu) {
                return -1;
            }
            i++;
            cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
        } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
            return -1;
        }
        if (cp < 0x80u) {
            rc = put(out, cap, &len, cp);
        } else if (cp < 0x800u) {
            rc = put(out, cap, &len, 0xC0u | (cp >> 6));
            rc |= put(out, cap, &len, 0x80u | (cp & 0x3Fu));
        } else if (cp < 0x10000u) {
            rc = put(out, cap, &len, 0xE0u | (cp >> 12));
            rc |= put(out, cap, &len, 0x80u | ((cp >> 6) & 0x3Fu));
            rc |= put(out, cap, &len, 0x80u | (cp & 0x3Fu));
        } else {
            rc = put(out, cap, &len, 0xF0u | (cp >> 18));
            rc |= put(out, cap, &len, 0x80u | ((cp >> 12) & 0x3Fu));
            rc |= put(out, cap, &len, 0x80u | ((cp >> 6) & 0x3Fu));
            rc |= put(out, cap, &len, 0x80u | (cp & 0x3Fu));
        }
        if (rc != 0) {
            return -1;
        }
    }
    out[len] = '\0';
    return (int)len;
}
