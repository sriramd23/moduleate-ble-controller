/* Host test for br_qtx (T15 capture repair). Synthetic writer only; not
 * hardware evidence. Build (root):
 *   cc -std=c11 -Wall -Wextra -Werror \
 *      -I firmware/esp32/controller_ble_runtime/main \
 *      tests/controller_qualification/test_br_qtx.c \
 *      firmware/esp32/controller_ble_runtime/main/br_qtx.c -o test_br_qtx
 * Exit 0 only if every check passes. */
#include <stdio.h>
#include <string.h>

#include "br_qtx.h"

static int s_checks, s_failed;
#define CHECK(c)                                                              \
    do {                                                                      \
        s_checks++;                                                           \
        if (!(c)) {                                                           \
            s_failed++;                                                       \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);                \
        }                                                                     \
    } while (0)

typedef struct {
    int ret;      /* fixed return; -2 = return full length */
    int calls;
    size_t last_len;
    char seen[256];
} fake_t;

static int fake_write(void *ctx, const void *buf, size_t len)
{
    fake_t *f = (fake_t *)ctx;
    f->calls++;
    f->last_len = len;
    if (len < sizeof f->seen) {
        memcpy(f->seen, buf, len);
        f->seen[len] = '\0';
    }
    return f->ret == -2 ? (int)len : f->ret;
}

static size_t put(char *buf, const char *s)
{
    memcpy(buf, s, strlen(s) + 1u);
    return strlen(s);
}

int main(void)
{
    br_qtx_t t;
    fake_t f = {.ret = -2};
    char buf[64];
    size_t n;

    /* Success: exactly one call with the frame + '\n'. */
    br_qtx_init(&t, fake_write, &f);
    n = put(buf, "QT1 ls=1 k=BOOT");
    CHECK(br_qtx_send(&t, buf, sizeof buf, n, 1u) == BR_QTX_OK);
    CHECK(f.calls == 1 && f.last_len == n + 1u && strcmp(f.seen, "QT1 ls=1 k=BOOT\n") == 0);
    CHECK(t.frames_ok == 1u && !br_qtx_failed(&t));
    CHECK(buf[n] == '\0');

    /* Zero return (ring-buffer/mutex timeout) is a failure, sticky after recovery. */
    f.ret = 0;
    n = put(buf, "QT1 ls=2 k=CNT");
    CHECK(br_qtx_send(&t, buf, sizeof buf, n, 2u) == BR_QTX_FAILED);
    CHECK(t.frames_failed == 1u && t.bytes_lost == n + 1u && br_qtx_failed(&t));
    CHECK(t.first_fail_ls == 2u && t.last_fail_ls == 2u);
    f.ret = -2;
    n = put(buf, "QT1 ls=3 k=CNT");
    CHECK(br_qtx_send(&t, buf, sizeof buf, n, 3u) == BR_QTX_OK);
    CHECK(br_qtx_failed(&t) && t.first_fail_ls == 2u && t.last_fail_ls == 2u);

    /* Partial, negative and over-reported returns are never success. */
    f.ret = 3;
    n = put(buf, "QT1 ls=4 k=TX");
    CHECK(br_qtx_send(&t, buf, sizeof buf, n, 4u) == BR_QTX_PARTIAL);
    CHECK(t.frames_partial == 1u && t.last_fail_ls == 4u);
    f.ret = -1;
    CHECK(br_qtx_send(&t, buf, sizeof buf, n, 5u) == BR_QTX_FAILED);
    f.ret = 1000;
    CHECK(br_qtx_send(&t, buf, sizeof buf, n, 6u) == BR_QTX_FAILED);
    CHECK(t.frames_failed == 3u && t.last_fail_ls == 6u);

    /* Rejections never call the writer: empty, no room for '\n', CR/LF/NUL. */
    f.ret = -2;
    f.calls = 0;
    CHECK(br_qtx_send(&t, buf, sizeof buf, 0u, 7u) == BR_QTX_REJECTED);
    CHECK(br_qtx_send(&t, buf, sizeof buf, sizeof buf, 8u) == BR_QTX_REJECTED);
    n = put(buf, "QT1 a\nb");
    CHECK(br_qtx_send(&t, buf, sizeof buf, n, 9u) == BR_QTX_REJECTED);
    n = put(buf, "QT1 a\rb");
    CHECK(br_qtx_send(&t, buf, sizeof buf, n, 10u) == BR_QTX_REJECTED);
    CHECK(br_qtx_send(&t, buf, sizeof buf, 10u, 11u) == BR_QTX_REJECTED); /* NUL inside */
    CHECK(f.calls == 0 && t.frames_rejected == 5u && t.last_fail_ls == 11u);
    {
        br_qtx_t z;
        br_qtx_init(&z, NULL, NULL);
        n = put(buf, "x");
        CHECK(br_qtx_send(&z, buf, sizeof buf, n, 0u) == BR_QTX_REJECTED && br_qtx_failed(&z));
        CHECK(z.first_fail_ls == 0u); /* non-QT1 frame: no ls attributed */
    }

    /* Status frame: CRC-32/ISO-HDLC check value and exact layout. */
    CHECK(br_qtx_crc32("123456789", 9u) == 0xCBF43926u);
    {
        char s[BR_QTX_STATUS_MAX];
        char expect[BR_QTX_STATUS_MAX];
        br_qtx_t c;
        int len;
        br_qtx_init(&c, fake_write, &f);
        len = br_qtx_format_status(&c, s, sizeof s);
        CHECK(len > 0 && strncmp(s, "QTX1 ok=0 fail=0 part=0 rej=0 lost=0 ff=0 lf=0 crc=", 51) == 0);
        snprintf(expect, sizeof expect, "QTX1 ok=0 fail=0 part=0 rej=0 lost=0 ff=0 lf=0 crc=%08lx",
                 (unsigned long)br_qtx_crc32(s, 46u));
        CHECK(strcmp(s, expect) == 0 && (size_t)len == strlen(expect));
        CHECK(br_qtx_format_status(&c, s, 20u) == -1);
    }

    /* Saturation. */
    t.bytes_lost = 0xFFFFFFF0u;
    f.ret = 0;
    n = put(buf, "QT1 ls=12 k=CNT abcdefghijklmnop");
    CHECK(br_qtx_send(&t, buf, sizeof buf, n, 12u) == BR_QTX_FAILED);
    CHECK(t.bytes_lost == 0xFFFFFFFFu);

    printf("br_qtx: %d checks, %d failed\n", s_checks, s_failed);
    return s_failed == 0 ? 0 : 1;
}
