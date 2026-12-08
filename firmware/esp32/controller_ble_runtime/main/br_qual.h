/*
 * br_qual.h - T15-PREP-22OCT opt-in qualification trace records (pure C17).
 *
 * No SDK include, no allocation, no clock read, no logging. Linked by the
 * ESP-IDF app (only exercised when CONFIG_CONTROLLER_BLE_RUNTIME_QUAL_TRACE=y)
 * and by tests/controller_qualification. Records are fixed-size copies built
 * by a producer task, sent through a FreeRTOS queue with timeout 0, and
 * formatted ONLY in logger context by the functions below.
 *
 * Wire format (schema 1), one line per record, ASCII:
 *   QT1 ls=<logger seq> k=<KIND> <key>=<value> ... *<CRC32 hex, 8 upper>
 * CRC-32 (IEEE 802.3, reflected 0xEDB88320, init/xorout 0xFFFFFFFF; the same
 * as Python zlib.crc32) over every byte from "QT1" up to, not including, the
 * " *" separator. The line may carry an ESP_LOG prefix; parsers search for
 * the "QT1 " token. All times are MCU esp_timer_get_time microseconds (clock
 * domain "mcu_us"); they are never comparable with host clocks.
 * Field meanings: DELIVERY.md (T15-PREP-22OCT, "QT1 schema").
 */
#ifndef BR_QUAL_H
#define BR_QUAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "br_policy.h"
#include "controller_report.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Design choices (first trial; not measured, see DELIVERY.md). */
#define BR_QUAL_SCHEMA          1u
#define BR_QUAL_SOURCE_ID       "T15-PREP-22OCT"
#define BR_QUAL_QUEUE_CAPACITY  256u /* records; not a guaranteed time buffer */
#define BR_QUAL_DRAIN_MAX       32u  /* records formatted per logger wake      */
#define BR_QUAL_DRAIN_MS        10u  /* logger wake period while tracing       */
#define BR_QUAL_COUNTER_WAKES   50u  /* CNT + status line every 50 wakes       */
#define BR_QUAL_LINE_MAX        320u

#define BR_QK_RAW   1u /* digital: raw GPIO sample changed (mask or valid)      */
#define BR_QK_BATCH 2u /* digital: br_producer_step emitted a batch             */
#define BR_QK_CONS  3u /* ble: batches drained and handled in one iteration     */
#define BR_QK_OWN   4u /* ble: readiness/phase/epoch/fault changed (iteration)  */
#define BR_QK_TX    5u /* ble: one real ctrl_ble_hid_send call and its result   */

#define BR_QP_DIGITAL 1u
#define BR_QP_BLE     2u

typedef struct {
    uint8_t kind, producer;
    uint32_t ps;  /* producer sequence 1.., assigned even if the send fails */
    int64_t t_us; /* RAW poll; BATCH sample_us; CONS/OWN owner now; TX before */
    union {
        struct {
            uint8_t mask;
            bool valid;
            uint32_t epoch;
        } raw;
        struct {
            uint32_t seq, epoch;
            uint8_t flags, count;
            br_edge_t edges[BR_BATCH_EDGES_MAX];
            bool queued; /* xQueueSend to the batch queue returned pdTRUE */
        } batch;
        struct {
            uint32_t it, n, first, last, epoch;
            uint8_t phase;
        } cons;
        struct {
            uint32_t it, generation, epoch, fault_total;
            uint8_t phase, last_fault;
            bool ready, latched;
        } own;
        struct {
            int64_t t_after_us;
            uint32_t it, generation, epoch;
            int32_t status, sdk_rc;
            uint8_t phase;
            uint8_t report[CONTROLLER_REPORT_SIZE];
        } tx;
    } u;
} br_qrec_t;

/* Producer-owned sequence and saturating loss counter. */
typedef struct {
    uint32_t next_ps; /* 1.. ; 0 after exhaustion */
    uint32_t drops;   /* saturating: queue refused or sequence exhausted */
    bool exhausted;
} br_qprod_t;

/* Copy published by each producer through its own length-one overwrite
 * mailbox, so loss stays visible even while the record queue is full. */
typedef struct {
    uint32_t last_ps;
    uint32_t drops;
    bool exhausted;
} br_qloss_t;

typedef struct {
    int64_t t_us;
    uint32_t press_ms, release_ms, gap_ms, tps, invert;
    uint32_t phase_active, tx_ok_code, edge_button, edge_encoder;
} br_qboot_t;

typedef struct {
    int64_t t_us;
    br_qloss_t dig, ble;
    bool dig_present, ble_present;
    uint32_t queue_hw;        /* max messages waiting seen by the logger */
    bool digital_present;
    uint32_t batch_dropped;   /* existing br_digital_latest_t counter    */
    bool status_present;
    uint32_t tx_ok, tx_fail;
    bool axis_present;
    uint8_t axis_owner_state;
    uint32_t adc_pairs, adc_skipped;
    int64_t adc_age_us, adc_hb_age_us; /* -1 when not computed */
} br_qcnt_t;

void br_qprod_init(br_qprod_t *p);
/* Assigns the next ps and producer id; false (and one drop) when exhausted. */
bool br_qprod_seal(br_qprod_t *p, br_qrec_t *r, uint8_t producer);
void br_qprod_note_drop(br_qprod_t *p);
void br_qprod_loss(const br_qprod_t *p, br_qloss_t *out);

uint32_t br_qual_crc32(const char *data, size_t len);

/* Each returns the line length (without NUL) or -1 when the kind is unknown
 * or the capacity is insufficient; the buffer is then not a valid record. */
int br_qual_format_rec(char *buf, size_t cap, uint32_t lseq, const br_qrec_t *r);
int br_qual_format_boot(char *buf, size_t cap, uint32_t lseq, const br_qboot_t *b);
int br_qual_format_cnt(char *buf, size_t cap, uint32_t lseq, const br_qcnt_t *c);
/* Fixed short record for a record that could not be formatted. */
int br_qual_format_err(char *buf, size_t cap, uint32_t lseq, uint32_t kind, uint32_t ps);

#ifdef __cplusplus
}
#endif

#endif /* BR_QUAL_H */
