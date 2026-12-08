/* Native tests for T15-PREP-22OCT pure parts: br_qual (records, CRC,
 * producer sequence/loss) and cq_fmt (logger path encoding). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "br_qual.h"
#include "cq_fmt.h"

static int s_checks, s_failed;
#define CHECK(c)                                                              \
    do {                                                                      \
        s_checks++;                                                           \
        if (!(c)) {                                                           \
            s_failed++;                                                       \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);                \
        }                                                                     \
    } while (0)

/* Line must end with " *XXXXXXXX" equal to the CRC of the preceding bytes. */
static int framed_ok(const char *line, int n)
{
    char want[16];
    if (n < 11 || line[n - 10] != ' ' || line[n - 9] != '*') {
        return 0;
    }
    snprintf(want, sizeof want, "%08X", (unsigned)br_qual_crc32(line, (size_t)n - 10u));
    return strcmp(line + n - 8, want) == 0;
}

static void test_crc(void)
{
    CHECK(br_qual_crc32("123456789", 9u) == 0xCBF43926u); /* CRC-32 check value */
    CHECK(br_qual_crc32("", 0u) == 0u);
}

static void test_records(void)
{
    char line[BR_QUAL_LINE_MAX];
    br_qrec_t r = {0};
    br_qboot_t b = {0};
    br_qcnt_t c = {0};
    int n;

    r.kind = BR_QK_TX;
    r.producer = BR_QP_BLE;
    r.ps = 7u;
    r.t_us = 1000;
    r.u.tx.t_after_us = 1250;
    r.u.tx.it = 3u;
    r.u.tx.generation = 1u;
    r.u.tx.epoch = 4u;
    r.u.tx.phase = 3u;
    r.u.tx.status = 0;
    r.u.tx.sdk_rc = 0;
    r.u.tx.report[0] = 0x01u;
    r.u.tx.report[5] = 0xFFu;
    n = br_qual_format_rec(line, sizeof line, 12u, &r);
    CHECK(n > 0 && framed_ok(line, n));
    CHECK(strstr(line, "QT1 ls=12 k=TX p=B ps=7 t0=1000 t1=1250 it=3 gen=1 ep=4 ph=3 st=0 "
                       "rc=0 r=0100000000FF *") == line);

    memset(&r, 0, sizeof r);
    r.kind = BR_QK_BATCH;
    r.producer = BR_QP_DIGITAL;
    r.ps = 1u;
    r.t_us = -5; /* signed time printed as-is (analyzer judges it) */
    r.u.batch.seq = 9u;
    r.u.batch.epoch = 2u;
    r.u.batch.count = 2u;
    r.u.batch.edges[0] = (br_edge_t){BR_EDGE_BUTTON, 0u, 1};
    r.u.batch.edges[1] = (br_edge_t){BR_EDGE_ENCODER, 0u, -1};
    r.u.batch.queued = false;
    n = br_qual_format_rec(line, sizeof line, 2u, &r);
    CHECK(n > 0 && framed_ok(line, n));
    CHECK(strstr(line, " t=-5 bs=9 ep=2 fl=0 n=2 e=1:0:1,2:0:-1 q=0 *") != NULL);
    r.u.batch.count = 0u;
    n = br_qual_format_rec(line, sizeof line, 3u, &r);
    CHECK(n > 0 && strstr(line, " n=0 e=- q=0") != NULL);

    memset(&r, 0, sizeof r);
    r.kind = BR_QK_RAW;
    r.producer = BR_QP_DIGITAL;
    r.ps = 2u;
    r.u.raw.mask = 0x0Fu;
    r.u.raw.valid = true;
    n = br_qual_format_rec(line, sizeof line, 4u, &r);
    CHECK(n > 0 && strstr(line, "k=RAW p=D ps=2 t=0 m=15 v=1 ep=0 *") != NULL);

    /* Unknown kind/producer and short buffers are explicit errors. */
    r.kind = 0u;
    CHECK(br_qual_format_rec(line, sizeof line, 1u, &r) == -1);
    r.kind = BR_QK_RAW;
    r.producer = 9u;
    CHECK(br_qual_format_rec(line, sizeof line, 1u, &r) == -1);
    r.producer = BR_QP_DIGITAL;
    CHECK(br_qual_format_rec(line, 20u, 1u, &r) == -1);
    CHECK(br_qual_format_rec(line, 0u, 1u, &r) == -1);

    b.press_ms = 10u;
    b.phase_active = 5u;
    n = br_qual_format_boot(line, sizeof line, 1u, &b);
    CHECK(n > 0 && framed_ok(line, n));
    CHECK(strstr(line, "QT1 ls=1 k=BOOT schema=1 src=T15-PREP-22OCT") == line);
    CHECK(strstr(line, " ph_active=5 ") != NULL);

    /* Absent inputs are "-" (unknown), never 0. */
    n = br_qual_format_cnt(line, sizeof line, 5u, &c);
    CHECK(n > 0 && framed_ok(line, n));
    CHECK(strstr(line, " dd=- dps=- dx=- bd=- bps=- bx=- bdrop=- txok=- txfail=-") != NULL);
    c.dig_present = true;
    c.dig.drops = 3u;
    c.dig.last_ps = 40u;
    n = br_qual_format_cnt(line, sizeof line, 6u, &c);
    CHECK(n > 0 && strstr(line, " dd=3 dps=40 dx=0 ") != NULL);

    n = br_qual_format_err(line, sizeof line, 7u, 2u, 11u);
    CHECK(n > 0 && framed_ok(line, n) && strstr(line, "k=ERR what=format kind=2 ps=11") != NULL);
}

static void test_producer(void)
{
    br_qprod_t p;
    br_qrec_t r = {0};
    br_qloss_t l;

    br_qprod_init(&p);
    br_qprod_loss(&p, &l);
    CHECK(l.last_ps == 0u && l.drops == 0u && !l.exhausted);
    CHECK(br_qprod_seal(&p, &r, BR_QP_DIGITAL) && r.ps == 1u && r.producer == BR_QP_DIGITAL);
    CHECK(br_qprod_seal(&p, &r, BR_QP_DIGITAL) && r.ps == 2u);
    br_qprod_note_drop(&p); /* a refused send keeps its ps: gap is visible */
    br_qprod_loss(&p, &l);
    CHECK(l.last_ps == 2u && l.drops == 1u);

    p.next_ps = UINT32_MAX;
    CHECK(br_qprod_seal(&p, &r, BR_QP_BLE) && r.ps == UINT32_MAX && p.exhausted);
    CHECK(!br_qprod_seal(&p, &r, BR_QP_BLE)); /* no wrap */
    br_qprod_loss(&p, &l);
    CHECK(l.exhausted && l.last_ps == UINT32_MAX && l.drops == 2u);

    p.drops = UINT32_MAX;
    br_qprod_note_drop(&p);
    CHECK(p.drops == UINT32_MAX); /* saturating */
}

static void test_pct(void)
{
    char out[64];
    static const wchar_t path[] = {'\\', '\\', '?', '\\', 'H', 'I', 'D', '#', ' ', '%', 0x00E9,
                                   0xD83D, 0xDE00, 0};
    static const wchar_t bad[] = {'a', 0xDC00, 0};
    CHECK(cq_pct_encode_utf16(L"AB", out, sizeof out) == 2 && strcmp(out, "AB") == 0);
    CHECK(cq_pct_encode_utf16(path, out, sizeof out) > 0);
    CHECK(strcmp(out, "\\\\?\\HID#%20%25%C3%A9%F0%9F%98%80") == 0);
    CHECK(cq_pct_encode_utf16(bad, out, sizeof out) == -1);
    CHECK(cq_pct_encode_utf16(L"ABCD", out, 4u) == -1); /* capacity */
}

int main(void)
{
    test_crc();
    test_records();
    test_producer();
    test_pct();
    printf("%d checks, %d failed\n", s_checks, s_failed);
    return s_failed == 0 ? 0 : 1;
}
