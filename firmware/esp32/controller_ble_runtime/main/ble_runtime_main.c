/*
 * ble_runtime_main.c - BLE-RUNTIME-20OCT bounded BLE/report owner app (K4/K7/K8).
 *
 * Adapted from controller_runtime_main.c (digital/acquire owners unchanged in
 * behaviour). Four task owners, released together by one startup barrier:
 *   digital (p3, ~1 ms): ONLY caller of ctrl_gpio_input_* / input_pipeline_*.
 *            Emits ordered change batches (br_producer_step) into the bounded
 *            batch queue (capacity 32, xQueueSend timeout 0, never blocks) and
 *            overwrites the latest-digital mailbox, which carries the
 *            saturating dropped-batch counter. Reads the app epoch from the
 *            owner's length-one control mailbox (xQueuePeek) each poll.
 *   acquire (p2, cooperative ~1 ms): ONLY caller of joystick_i2c_adapter_* and
 *            joystick_acq_*; unchanged from controller_runtime.
 *   ble     (p2, ~20 ms vTaskDelay, no catch-up): ONLY caller of
 *            ctrl_ble_hid_*, ctrl_owner_bridge_* and controller_owner_* (via
 *            br_session_*). Each SDK call is bounded by the adapter's job wait;
 *            wall time is NOT proven bounded (see README limitations).
 *   logger  (p1, 500 ms): peeks copies (axis, digital, owner status) and logs one
 *            bounded line. Never touches the BLE core state.
 * Synchronization: every cross-task value is a plain struct copied through a
 * FreeRTOS queue (batch queue, three length-one overwrite mailboxes, one
 * length-one epoch control mailbox). No plain shared globals are written after
 * the barrier is released; s_handles is written only before release.
 *
 * SETTINGS-22OCT boot phase (app_main, before any queue/task, BLE or ADC):
 * app_main is the only caller of the NVS flash init (bond + profile store,
 * never erased or retried) and of br_store_* (br_settings_nvs.c), and is the
 * bootstrap GPIO owner. It samples raw GPIO for the 8 s boot window
 * (br_boot_gesture_*), performs at most one explicit save of the measured
 * profile (with read-back) or a read-only load, and starts the runtime only
 * on BR_BOOT_RUN. The final configuration s_runtime is written once before
 * task creation and passed to tasks as a const pointer (never written again).
 * GPIO handoff: the configured s_gpio adapter passes to the digital task at
 * task creation; app_main never touches it afterwards. Every path that does
 * not hand it off deconfigures it and logs the checked result.
 *
 * INERT BY DEFAULT: unless CONFIG_CONTROLLER_BLE_RUNTIME_BENCH_ENABLE=y (root
 * only, after review), app_main logs once and returns: no queue, task, GPIO,
 * I2C, NVS or Bluetooth initialization. The enabled path is ordinary C read
 * through a volatile and is compiled and linked in both configurations.
 * No boot advertising; pairing only after the deliberate chord (README).
 *
 * T15-PREP-22OCT QUALIFICATION TRACE (opt-in, off by default and off in the
 * ordinary bench overlay): only with CONFIG_CONTROLLER_BLE_RUNTIME_QUAL_TRACE=y
 * (main/sdkconfig.qualification.defaults layered after the bench overlay)
 * runtime_start also creates one fixed-capacity record queue and two
 * length-one loss mailboxes. Producers (digital, ble) copy br_qrec_t records
 * with xQueueSend timeout 0 (never block, no printf/allocation), keep their
 * own sequence and saturating drop counter (br_qual.h) and publish it through
 * their own overwrite mailbox. Only the logger formats/prints (bounded drain).
 * The TX record wraps the real ctrl_ble_hid_send with esp_timer_get_time
 * before/after; the call, its arguments and its result are unchanged. With
 * the option off every hook is skipped (queue handle NULL) and the transport,
 * logger cadence and all policies are exactly the previous ones.
 *
 * PRIVATE-TEST IDENTITY WARNING: PnP VID 0x1209 / PID 0x0001 (pid.codes
 * private-testing allocation, accessed 20 Oct 2026) is NOT unique and is for
 * in-house testing only; never redistribute, sell or manufacture with it.
 */
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "esp_err.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "ads1115.h"
#include "br_policy.h"
#include "br_qual.h"
#include "br_settings.h"
#include "br_settings_nvs.h"
#include "ctrl_ble_hid.h"
#include "ctrl_gpio_input.h"
#include "input_pipeline.h"
#include "joystick_acquisition.h"
#include "joystick_i2c_adapter.h"
#include "motion_profile.h"
#include "runtime_motion.h"
#include "runtime_snapshot.h"

#if ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(5, 5, 5)
#error "controller_ble_runtime is pinned to ESP-IDF v5.5.5"
#endif
#if !defined(CONFIG_IDF_TARGET_ESP32S3) || !CONFIG_IDF_TARGET_ESP32S3
#error "controller_ble_runtime targets ESP32-S3 only"
#endif
#if !defined(CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG) || !CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#error "primary console must be USB Serial/JTAG"
#endif
#if !defined(CONFIG_ESP_CONSOLE_SECONDARY_NONE) || !CONFIG_ESP_CONSOLE_SECONDARY_NONE
#error "secondary console must be disabled"
#endif
#if CONFIG_FREERTOS_HZ != 1000
#error "CONFIG_FREERTOS_HZ must be 1000 for the nominal 1 ms owner steps"
#endif
#if !defined(CONFIG_BT_NIMBLE_ENABLED) || !CONFIG_BT_NIMBLE_ENABLED
#error "NimBLE host is required"
#endif
#if defined(CONFIG_BT_BLUEDROID_ENABLED) && CONFIG_BT_BLUEDROID_ENABLED
#error "Bluedroid must be disabled"
#endif
#if defined(CONFIG_BT_NIMBLE_ROLE_CENTRAL) && CONFIG_BT_NIMBLE_ROLE_CENTRAL
#error "peripheral only: central role must be disabled"
#endif
#if !INCLUDE_vTaskSuspend || !INCLUDE_xTaskDelayUntil || !INCLUDE_uxTaskGetStackHighWaterMark
#error "required FreeRTOS task APIs are not enabled in this configuration"
#endif

#if defined(CONFIG_CONTROLLER_BLE_RUNTIME_BENCH_ENABLE) && CONFIG_CONTROLLER_BLE_RUNTIME_BENCH_ENABLE
#define BR_BENCH_ENABLED 1
#else
#define BR_BENCH_ENABLED 0
#endif
/* Kconfig makes QUAL_TRACE depend on BENCH_ENABLE; checked again here. */
#if BR_BENCH_ENABLED && defined(CONFIG_CONTROLLER_BLE_RUNTIME_QUAL_TRACE) && \
    CONFIG_CONTROLLER_BLE_RUNTIME_QUAL_TRACE
#define BR_QUAL_ENABLED 1
#else
#define BR_QUAL_ENABLED 0
#endif
#include "br_qtx.h"
#if BR_QUAL_ENABLED
/* Qualification build only: the driver is never linked or installed otherwise. */
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
/* D3 follow-up: runtime_start silences ESP_LOG with esp_log_level_set; with
 * dynamic level control off that call cannot suppress anything (IDF v5.5). */
#if !defined(CONFIG_LOG_DYNAMIC_LEVEL_CONTROL)
#error "QUAL_TRACE requires CONFIG_LOG_DYNAMIC_LEVEL_CONTROL (console log suppression)"
#endif
#endif
_Static_assert(BR_QUAL_DRAIN_MS * BR_QUAL_COUNTER_WAKES == 500u, "CNT period = status period");

_Static_assert(INPUT_PIPELINE_BIT_LEFT == CTRL_GPIO_IN_LEFT, "left bit");
_Static_assert(INPUT_PIPELINE_BIT_RIGHT == CTRL_GPIO_IN_RIGHT, "right bit");
_Static_assert(INPUT_PIPELINE_BIT_MIDDLE == CTRL_GPIO_IN_MIDDLE, "middle bit");
_Static_assert(INPUT_PIPELINE_BIT_ENABLE == CTRL_GPIO_IN_ENABLE, "enable bit");
_Static_assert(INPUT_PIPELINE_BIT_ENC_A == CTRL_GPIO_IN_ENC_A, "encoder A bit");
_Static_assert(INPUT_PIPELINE_BIT_ENC_B == CTRL_GPIO_IN_ENC_B, "encoder B bit");
_Static_assert(JOYSTICK_I2C_FAULT_NONE == 0 && ESP_OK == 0, "zero means no error");
_Static_assert(BR_PAIRING_WINDOW_MS <= CTRL_BLE_PAIRING_MAX_MS, "pairing window");

/* Design choices (bytes). The BLE owner holds br_session_t (~0.5 KB) and calls
 * into NimBLE job submission; reported as a high-water mark. */
#define BR_DIGITAL_STACK 3072u
#define BR_ACQ_STACK     4096u
#define BR_BLE_STACK     6144u
#define BR_LOGGER_STACK  6144u
_Static_assert(BR_DIGITAL_STACK >= configMINIMAL_STACK_SIZE, "digital stack");
_Static_assert(BR_BLE_STACK >= configMINIMAL_STACK_SIZE, "ble stack");

#define BR_DIGITAL_PRIORITY 3u
#define BR_ACQ_PRIORITY     2u
#define BR_BLE_PRIORITY     2u
#define BR_LOGGER_PRIORITY  1u
_Static_assert(BR_DIGITAL_PRIORITY < configMAX_PRIORITIES, "priority range");

#define BR_STEP_TICKS       pdMS_TO_TICKS(1)
#define BR_BLE_TICKS        pdMS_TO_TICKS(20)
#define BR_LOG_PERIOD_TICKS pdMS_TO_TICKS(500)
_Static_assert(pdMS_TO_TICKS(1) == 1, "1 ms must be one tick");

#define BR_I2C_TRANSFER_TIMEOUT_MS 5
#define BR_STOP_RETRY_MAX          50u /* end_session BUSY retries (~1 s)    */
#define BR_RELEASE_BIT             ((EventBits_t)1u)
#define BR_BLE_INITIALIZED_BIT     ((EventBits_t)2u)
#define BR_LINE_MAX                1024u

static const char *TAG = "ble_runtime";
static volatile const bool s_bench_enabled = (BR_BENCH_ENABLED != 0);
static volatile const bool s_qual_enabled = (BR_QUAL_ENABLED != 0);
static const char *QTAG = "brq";

static const ctrl_gpio_input_config s_gpio_config = {
    .pins = {
        [CTRL_GPIO_IN_LEFT] = {4, CTRL_GPIO_ACTIVE_LOW, CTRL_GPIO_PULL_UP},
        [CTRL_GPIO_IN_RIGHT] = {5, CTRL_GPIO_ACTIVE_LOW, CTRL_GPIO_PULL_UP},
        [CTRL_GPIO_IN_MIDDLE] = {6, CTRL_GPIO_ACTIVE_LOW, CTRL_GPIO_PULL_UP},
        [CTRL_GPIO_IN_ENABLE] = {7, CTRL_GPIO_ACTIVE_LOW, CTRL_GPIO_PULL_UP},
        [CTRL_GPIO_IN_ENC_A] = {8, CTRL_GPIO_ACTIVE_HIGH, CTRL_GPIO_PULL_NONE},
        [CTRL_GPIO_IN_ENC_B] = {9, CTRL_GPIO_ACTIVE_HIGH, CTRL_GPIO_PULL_NONE},
    },
    .allowed_mask = 0x3F0u,
};

/* The only profile a boot save may install: the measured 20 Oct profile and
 * the existing pipeline timing (unchanged values). Not new calibration. */
static const br_runtime_config_t s_measured_config = {
    .profile = MOTION_PROFILE_INITIALIZER,
    .pipeline = {
        .button = {.press_ms = 10u, .release_ms = 10u, .maximum_gap_ms = 20u},
        .encoder = {.transitions_per_step = 4u, .invert = 0u},
    },
};

/* Written once by app_main before task creation; tasks get a const pointer. */
static br_runtime_config_t s_runtime;
/* Bootstrap GPIO owner (app_main) until handed to the digital task. */
static ctrl_gpio_input s_gpio;

static const joystick_i2c_config_t s_i2c_config = {
    .port = 0, .sda_gpio = 1, .scl_gpio = 2, .reviewed_pin_mask = 0x6u, .addr7 = 0x48u,
    .transfer_timeout_ms = BR_I2C_TRANSFER_TIMEOUT_MS,
    .electrical_reviewed = (BR_BENCH_ENABLED != 0),
};

/* LOCAL PRIVATE-TEST PROFILE ONLY (docs/controller-ble-runtime-review-2026-10-20.md):
 * pid.codes 1209/0001 private testing, NOT unique, in-house use only; not for
 * redistribution, sale or manufacturing. bcdDevice 0x0001 = software test
 * revision (design). Production identity unresolved; no qualification claim. */
static const ctrl_ble_config s_ble_config = {
    .device_name = "DeskCtrl-Test",
    .pnp = {.vendor_id_source = CTRL_BLE_PNP_SOURCE_USB_IF, .vendor_id = 0x1209u,
            .product_id = 0x0001u, .product_version = 0x0001u, .identity_reviewed = true},
    .power_source = CTRL_BLE_POWER_USB_ONLY_NO_BATTERY,
};

/* Owner status copy for the logger (no pointers, no core objects). */
typedef struct {
    int64_t now_us;
    uint8_t init_result;      /* BR_INIT_*                              */
    int32_t config_status, nvs_rc, ble_status, ble_sdk_rc;
    int32_t poll_status;
    bool ready, pairing;
    uint32_t generation, epoch;
    int64_t pairing_left_ms;
    int32_t begin_status, begin_rc, end_status, end_rc;
    uint32_t pairing_requests, stop_retries;
    uint8_t phase;
    int32_t owner_st, last_tx, last_sdk_rc;
    uint32_t tx_ok, tx_fail, overflow, failed_submit, motion_overwrite;
    uint32_t neutral_ack, rearm;
    int32_t last_fault;
    uint32_t faults[BR_FAULT_COUNT];
    uint32_t batches_rx, old_epoch, ignored, dropped_seen;
    bool latched;
    int32_t rm_status;
    int16_t dx, dy;
    uint32_t chord_fire, chord_reset;
    uint32_t ble_hw;
} br_status_t;

typedef struct {
    EventGroupHandle_t barrier;
    QueueHandle_t batch_queue, digital_mailbox, axis_mailbox, status_mailbox, epoch_mailbox;
    QueueHandle_t qual_queue, qual_dig_loss, qual_ble_loss; /* NULL unless QUAL_TRACE */
    TaskHandle_t digital_task, acq_task, ble_task, logger_task;
} br_handles_t;

static br_handles_t s_handles;

/* ------------------------- qualification trace -------------------------- */

/* Producer side: copy only, timeout 0. A refused send is a counted drop and
 * leaves a gap in the producer sequence (both are visible to the analyzer). */
static void qual_send(br_qprod_t *p, br_qrec_t *r, uint8_t producer)
{
    if (br_qprod_seal(p, r, producer) && xQueueSend(s_handles.qual_queue, r, 0) != pdTRUE) {
        br_qprod_note_drop(p);
    }
}

static void qual_publish_loss(QueueHandle_t mailbox, const br_qprod_t *p, br_qloss_t *last)
{
    br_qloss_t now;
    br_qprod_loss(p, &now);
    if (now.last_ps != last->last_ps || now.drops != last->drops ||
        now.exhausted != last->exhausted) {
        *last = now;
        (void)xQueueOverwrite(mailbox, &now); /* length one: always pdPASS */
    }
}

static void wait_release(void)
{
    while ((xEventGroupWaitBits(s_handles.barrier, BR_RELEASE_BIT, pdFALSE, pdTRUE,
                                portMAX_DELAY) & BR_RELEASE_BIT) == 0u) {
    }
}

static _Noreturn void stop_owner(void)
{
    for (;;) {
        vTaskSuspend(NULL);
    }
}

/* ---------------------------- digital owner ---------------------------- */

static void digital_task(void *arg)
{
    const br_runtime_config_t *cfg = (const br_runtime_config_t *)arg;
    const ctrl_gpio_input *gpio = &s_gpio; /* handed off by app_main, configured */
    input_pipeline pipeline;
    br_producer_t producer;
    br_digital_latest_t latest = {0};
    input_pipeline_status pst;
    br_qprod_t qprod;
    br_qloss_t qloss = {0};
    bool q_have_raw = false, q_raw_valid = false;
    uint8_t q_raw_mask = 0u;
    bool qual;

    wait_release();
    qual = s_handles.qual_queue != NULL; /* written before release only */
    br_producer_init(&producer);
    br_qprod_init(&qprod);

    /* Validated at boot; checked again because this owner consumes it. */
    pst = input_pipeline_init(&pipeline, &cfg->pipeline);
    if (pst != INPUT_PIPELINE_OK) {
        rt_digital_mark_init_failed(&latest.snap, RT_DIGITAL_STAGE_PIPELINE_INIT, (int32_t)pst,
                                    esp_timer_get_time());
        (void)xQueueOverwrite(s_handles.digital_mailbox, &latest); /* always pdPASS */
        stop_owner();
    }

    for (;;) {
        ctrl_gpio_sample sample;
        br_batch_t batch;
        uint32_t epoch = 0u;
        int64_t now_us, now_ms;

        /* 0 until the BLE owner publishes epoch 1 (no batches before). */
        if (xQueuePeek(s_handles.epoch_mailbox, &epoch, 0) != pdTRUE) {
            epoch = 0u;
        }
        (void)ctrl_gpio_input_read(gpio, &sample); /* non-OK => valid false */
        now_us = esp_timer_get_time();
        now_ms = now_us < 0 ? -1 : now_us / 1000;
        pst = input_pipeline_step(&pipeline, now_ms, sample.valid, sample.active_mask);
        if (br_producer_step(&producer, &pipeline, pst, now_us, epoch, &batch)) {
            bool queued = xQueueSend(s_handles.batch_queue, &batch, 0) == pdTRUE;
            if (!queued && latest.dropped_batches != UINT32_MAX) {
                latest.dropped_batches++; /* queue full: visible via the mailbox */
            }
            if (qual) { /* after the real send: the batch is never delayed */
                br_qrec_t r = {0};
                r.kind = BR_QK_BATCH;
                r.t_us = batch.sample_us;
                r.u.batch.seq = batch.seq;
                r.u.batch.epoch = batch.epoch;
                r.u.batch.flags = batch.flags;
                r.u.batch.count = batch.count;
                memcpy(r.u.batch.edges, batch.edges, sizeof(r.u.batch.edges));
                r.u.batch.queued = queued;
                qual_send(&qprod, &r, BR_QP_DIGITAL);
            }
        }
        /* Batch first, then snapshot: a snapshot never precedes its batch. */
        rt_digital_fill_from_pipeline(&latest.snap, &pipeline, pst, sample.valid, now_us);
        br_producer_fill_latest(&producer, &latest, epoch);
        (void)xQueueOverwrite(s_handles.digital_mailbox, &latest);
        if (qual) {
            /* Raw change record (mask or validity) with this poll's timestamp. */
            uint8_t m = (uint8_t)(sample.active_mask & 0xFFu);
            if (!q_have_raw || m != q_raw_mask || sample.valid != q_raw_valid) {
                br_qrec_t r = {0};
                r.kind = BR_QK_RAW;
                r.t_us = now_us;
                r.u.raw.mask = m;
                r.u.raw.valid = sample.valid;
                r.u.raw.epoch = epoch;
                qual_send(&qprod, &r, BR_QP_DIGITAL);
                q_have_raw = true;
                q_raw_mask = m;
                q_raw_valid = sample.valid;
            }
            qual_publish_loss(s_handles.qual_dig_loss, &qprod, &qloss);
        }
        vTaskDelay(BR_STEP_TICKS);
    }
}

/* -------------------------- acquisition owner -------------------------- */

static void axis_copy_adapter(rt_axis_snapshot_t *snap, const joystick_i2c_adapter_t *a)
{
    snap->adapter_state = (uint8_t)a->state;
    snap->adapter_fault = (uint8_t)a->fault;
    snap->bus_status = (int32_t)a->last_bus_status;
    snap->sdk_err = (int32_t)a->last_sdk_err;
}

static void acq_fail(rt_axis_snapshot_t *snap, joystick_i2c_adapter_t *adapter, uint8_t stage,
                     int32_t result)
{
    rt_axis_mark_init_failed(snap, stage, result, esp_timer_get_time());
    snap->cleanup_result = (int32_t)JOYSTICK_I2C_OK;
    if (adapter->state != JOYSTICK_I2C_STATE_UNINIT) {
        snap->cleanup_result = (int32_t)joystick_i2c_adapter_deinit(adapter);
    }
    axis_copy_adapter(snap, adapter);
    (void)xQueueOverwrite(s_handles.axis_mailbox, snap);
    stop_owner();
}

static void acq_task(void *arg)
{
    joystick_i2c_adapter_t adapter = {0};
    ads1115_dev_t dev = {0};
    joystick_acq_t acq = {0};
    rt_axis_snapshot_t snap = {0};
    joystick_acq_config_t cfg;
    joystick_i2c_result_t ir;
    joystick_acq_result_t ar;

    (void)arg;
    wait_release();

    /* Radio/NVS startup may suspend execution across a conversion deadline.
     * Begin acquisition only after BLE initialization completes; never relax
     * the channel deadline or automatically restart a faulted acquisition. */
    while ((xEventGroupWaitBits(s_handles.barrier, BR_BLE_INITIALIZED_BIT, pdFALSE,
                                pdTRUE, portMAX_DELAY) & BR_BLE_INITIALIZED_BIT) == 0u) {
    }
    ir = joystick_i2c_adapter_init(&adapter, &s_i2c_config);
    if (ir != JOYSTICK_I2C_OK) {
        acq_fail(&snap, &adapter, RT_AXIS_STAGE_ADAPTER_INIT, (int32_t)ir);
    }
    ir = joystick_i2c_adapter_bind(&adapter, &dev);
    if (ir != JOYSTICK_I2C_OK) {
        acq_fail(&snap, &adapter, RT_AXIS_STAGE_ADAPTER_BIND, (int32_t)ir);
    }
    cfg.dev = &dev;
    cfg.now_us = joystick_i2c_adapter_now64;
    cfg.clock_ctx = &adapter;
    cfg.period_us = JOYSTICK_ACQ_PERIOD_US;
    cfg.stale_limit_us = JOYSTICK_ACQ_STALE_LIMIT_US;
    ar = joystick_acq_init(&acq, &cfg);
    if (ar != JOYSTICK_ACQ_OK) {
        acq_fail(&snap, &adapter, RT_AXIS_STAGE_ENGINE_INIT, (int32_t)ar);
    }
    ar = joystick_acq_restart(&acq);
    if (ar != JOYSTICK_ACQ_OK) {
        acq_fail(&snap, &adapter, RT_AXIS_STAGE_RESTART, (int32_t)ar);
    }

    for (;;) {
        joystick_acq_pair_t pair;
        joystick_acq_step_t step;
        int64_t now = 0;
        int64_t due = 0;
        TickType_t wait = BR_STEP_TICKS;

        step = joystick_acq_step(&acq);
        if (step == JOYSTICK_ACQ_STEP_PAIR_PUBLISHED) {
            rt_sat_inc_u32(&snap.completed_pairs);
        }
        if (!joystick_i2c_adapter_now64(&adapter, &now)) {
            joystick_acq_pair_t none = {0};
            rt_axis_fill_from_engine(&snap, &acq, &none, snap.published_us);
            snap.owner_state = RT_OWNER_FAULTED;
            snap.init_stage = RT_AXIS_STAGE_CLOCK;
            axis_copy_adapter(&snap, &adapter);
            (void)xQueueOverwrite(s_handles.axis_mailbox, &snap);
            stop_owner();
        }
        (void)joystick_acq_get_pair(&acq, now, &pair); /* invalid => pair_valid false */
        rt_axis_fill_from_engine(&snap, &acq, &pair, now);
        axis_copy_adapter(&snap, &adapter);
        (void)xQueueOverwrite(s_handles.axis_mailbox, &snap);
        if (acq.state == JOYSTICK_ACQ_STATE_FAULT) {
            stop_owner();
        }
        if (joystick_acq_next_due_us(&acq, &due) && due > now) {
            int64_t ms = (due - now + 999) / 1000;
            if (ms > (int64_t)(JOYSTICK_ACQ_PERIOD_US / 1000u)) {
                ms = (int64_t)(JOYSTICK_ACQ_PERIOD_US / 1000u);
            }
            wait = (TickType_t)ms;
        }
        vTaskDelay(wait);
    }
}

/* ------------------------------ BLE owner ------------------------------ */

static br_session_t s_session; /* BLE owner task only (static: stack size) */

/* BLE owner task only: trace producer state and the transport wrapper ctx. */
typedef struct {
    const br_session_t *s;
    uint32_t it; /* owner iteration, saturating */
    br_qprod_t prod;
    br_qloss_t loss;
    bool have_own;
    br_qrec_t last_own;
} qual_ble_t;
static qual_ble_t s_qble;

/* Transport used only while tracing: the real ctrl_ble_hid_send with the
 * same arguments (ctx NULL as in the untraced path) and result, bracketed by
 * esp_timer_get_time. The record is queued after t1, outside the bracket. */
static ctrl_tx_status qual_tx(void *ctx, const uint8_t report[CONTROLLER_REPORT_SIZE],
                              uint32_t generation, int *sdk_rc)
{
    qual_ble_t *qb = (qual_ble_t *)ctx;
    br_qrec_t r = {0};
    int64_t t0 = esp_timer_get_time();
    ctrl_tx_status st = ctrl_ble_hid_send(NULL, report, generation, sdk_rc);
    int64_t t1 = esp_timer_get_time();

    r.kind = BR_QK_TX;
    r.t_us = t0;
    r.u.tx.t_after_us = t1;
    r.u.tx.it = qb->it;
    r.u.tx.generation = generation;
    r.u.tx.epoch = qb->s->epoch;
    r.u.tx.phase = qb->s->owner.phase;
    r.u.tx.status = (int32_t)st;
    r.u.tx.sdk_rc = sdk_rc != NULL ? (int32_t)*sdk_rc : INT32_MIN; /* MIN = unavailable */
    memcpy(r.u.tx.report, report, CONTROLLER_REPORT_SIZE);
    qual_send(&qb->prod, &r, BR_QP_BLE);
    return st;
}

static void qual_ble_iteration_end(qual_ble_t *qb, const br_session_t *s, int64_t now_us)
{
    br_qrec_t r = {0};
    uint32_t total = 0u;
    unsigned i;
    for (i = 0u; i < (unsigned)BR_FAULT_COUNT; i++) {
        total = (UINT32_MAX - total < s->fault_count[i]) ? UINT32_MAX : total + s->fault_count[i];
    }
    r.kind = BR_QK_OWN;
    r.u.own.ready = s->bridge.ready;
    r.u.own.generation = s->bridge.generation;
    r.u.own.phase = s->owner.phase;
    r.u.own.epoch = s->epoch;
    r.u.own.latched = s->latched;
    r.u.own.last_fault = (uint8_t)s->last_fault;
    r.u.own.fault_total = total;
    /* Observed at iteration end: intermediate states inside one iteration
     * are not visible (documented limitation). */
    if (!qb->have_own || r.u.own.ready != qb->last_own.u.own.ready ||
        r.u.own.generation != qb->last_own.u.own.generation ||
        r.u.own.phase != qb->last_own.u.own.phase || r.u.own.epoch != qb->last_own.u.own.epoch ||
        r.u.own.latched != qb->last_own.u.own.latched ||
        r.u.own.last_fault != qb->last_own.u.own.last_fault ||
        r.u.own.fault_total != qb->last_own.u.own.fault_total) {
        qb->have_own = true;
        qb->last_own = r;
        r.t_us = now_us;
        r.u.own.it = qb->it;
        qual_send(&qb->prod, &r, BR_QP_BLE);
    }
    qual_publish_loss(s_handles.qual_ble_loss, &qb->prod, &qb->loss);
}

static void ble_publish(br_status_t *st, const br_session_t *s, int64_t now_us)
{
    unsigned i;
    st->now_us = now_us;
    st->ready = s->bridge.ready;
    st->generation = s->bridge.generation;
    st->epoch = s->epoch;
    st->phase = s->owner.phase;
    st->owner_st = (int32_t)s->last_owner_st;
    st->last_tx = (int32_t)s->bridge.last_tx;
    st->last_sdk_rc = (int32_t)s->bridge.last_sdk_rc;
    st->tx_ok = s->tx_ok;
    st->tx_fail = s->bridge.tx_fail_count;
    st->overflow = s->owner.overflow_count;
    st->failed_submit = s->owner.failed_submit_count;
    st->motion_overwrite = s->owner.motion_overwrite_count;
    st->neutral_ack = s->neutral_ack;
    st->rearm = s->rearm_count;
    st->last_fault = (int32_t)s->last_fault;
    for (i = 0u; i < (unsigned)BR_FAULT_COUNT; i++) {
        st->faults[i] = s->fault_count[i];
    }
    st->batches_rx = s->batches_rx;
    st->old_epoch = s->batches_old_epoch;
    st->ignored = s->batches_ignored;
    st->dropped_seen = s->dropped_seen;
    st->latched = s->latched;
    st->rm_status = (int32_t)s->last_rm;
    st->dx = s->last_dx;
    st->dy = s->last_dy;
    st->chord_fire = s->chord.fire_count;
    st->chord_reset = s->chord.reset_count;
    st->ble_hw = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
    (void)xQueueOverwrite(s_handles.status_mailbox, st); /* length one: always pdPASS */
}

static void ble_task(void *arg)
{
    const br_runtime_config_t *cfg = (const br_runtime_config_t *)arg;
    br_status_t st = {0};
    br_session_t *s = &s_session;
    ctrl_ble_transition t;
    ctrl_ble_status bs;
    int rc = 0;
    int64_t deadline_us = 0;
    uint32_t published_epoch = 0u;
    controller_owner_status os;
    esp_err_t nvs;

    wait_release();

    st.config_status = (int32_t)ctrl_ble_hid_validate_config(&s_ble_config);
    st.begin_status = -1;
    st.end_status = -1;
    if (s_handles.qual_queue != NULL) {
        s_qble.s = s;
        br_qprod_init(&s_qble.prod);
        os = br_session_init(s, qual_tx, &s_qble); /* real transport, timed */
    } else {
        os = br_session_init(s, ctrl_ble_hid_send, NULL); /* actual transport only */
    }
    /* NVS (bond store) was initialized by the boot phase; the runtime is only
     * started when that returned ESP_OK, so the result is ESP_OK here. */
    nvs = ESP_OK;
    st.nvs_rc = (int32_t)nvs;
    if (st.config_status == 0 && nvs == ESP_OK) {
        st.ble_status = (int32_t)ctrl_ble_hid_init(&s_ble_config, &rc);
        st.ble_sdk_rc = (int32_t)rc;
    }
    st.init_result = br_init_classify((int)st.config_status, (int)nvs, (int)st.ble_status,
                                      (int)os);
    if (st.init_result != BR_INIT_OK) {
        /* Explicit failure: nothing advertises or sends; producer never gets
         * an epoch, so it emits no batch. Status stays visible to the logger. */
        ble_publish(&st, s, esp_timer_get_time());
        stop_owner();
    }
    (void)xEventGroupSetBits(s_handles.barrier, BR_BLE_INITIALIZED_BIT);

    for (;;) {
        br_batch_t batches[BR_DRAIN_MAX];
        br_digital_latest_t dl = {0}; /* zero = ABSENT if never published */
        rt_axis_snapshot_t ax = {0};
        bool dl_present, ax_present;
        unsigned n = 0u, i;
        int64_t now_us;

        if (s_qble.it != UINT32_MAX) {
            s_qble.it++; /* used only by trace records */
        }
        /* 1. Adapter readiness (never fabricated here). */
        bs = ctrl_ble_hid_poll(&t);
        st.poll_status = (int32_t)bs;
        (void)br_session_apply_link(s, &t); /* failure handled inside as fault */

        /* 2. Copies first (bounded drain), then one clock read. */
        while (n < BR_DRAIN_MAX && xQueueReceive(s_handles.batch_queue, &batches[n], 0) == pdTRUE) {
            n++;
        }
        dl_present = xQueuePeek(s_handles.digital_mailbox, &dl, 0) == pdTRUE;
        ax_present = xQueuePeek(s_handles.axis_mailbox, &ax, 0) == pdTRUE;
        now_us = esp_timer_get_time();

        /* 3. Pairing window: once ready the window has served its purpose; an
         * expired, never-ready window is stopped (no silent re-advertising). */
        if (st.pairing && s->bridge.ready) {
            st.pairing = false;
        } else if (st.pairing && now_us >= deadline_us) {
            bs = ctrl_ble_hid_end_session(&t, &rc);
            st.end_status = (int32_t)bs;
            st.end_rc = (int32_t)rc;
            if (bs == CTRL_BLE_BUSY && st.stop_retries < BR_STOP_RETRY_MAX) {
                st.stop_retries++; /* retry the stop only (adapter contract) */
            } else {
                st.pairing = false; /* OK, or final result logged */
            }
            (void)br_session_apply_link(s, &t);
        }

        /* 4. Ordered events, then latest state and motion. */
        for (i = 0u; i < n; i++) {
            br_session_on_batch(s, &batches[i], now_us);
        }
        if (s_handles.qual_queue != NULL && n > 0u) {
            br_qrec_t r = {0};
            r.kind = BR_QK_CONS;
            r.t_us = now_us;
            r.u.cons.it = s_qble.it;
            r.u.cons.n = n;
            r.u.cons.first = batches[0].seq;
            r.u.cons.last = batches[n - 1u].seq;
            r.u.cons.epoch = s->epoch;       /* after handling these batches */
            r.u.cons.phase = s->owner.phase;
            qual_send(&s_qble.prod, &r, BR_QP_BLE);
        }
        br_session_on_latest(s, &cfg->profile, &dl, dl_present, &ax, ax_present, now_us);

        /* 5. Deliberate pairing gesture (only while not ready, no window). */
        if (br_chord_step(&s->chord, &dl, dl_present, now_us,
                          !s->bridge.ready && !st.pairing && !s->latched)) {
            br_session_new_epoch(s); /* chord edges can never rearm */
            st.pairing_requests++;
            bs = ctrl_ble_hid_begin_pairing(BR_PAIRING_WINDOW_MS, &t, &rc);
            st.begin_status = (int32_t)bs;
            st.begin_rc = (int32_t)rc;
            if (bs == CTRL_BLE_OK) {
                st.pairing = true;
                st.stop_retries = 0u;
                deadline_us = now_us + (int64_t)BR_PAIRING_WINDOW_MS * 1000;
            } /* NOT_SYNCED/BUSY/SDK_ERROR: logged; needs a new gesture */
            (void)br_session_apply_link(s, &t);
        }

        /* 6. Bounded submissions (neutral first after any link/fault). */
        br_session_service(s);

        if (s->epoch != published_epoch) {
            (void)xQueueOverwrite(s_handles.epoch_mailbox, &s->epoch);
            published_epoch = s->epoch;
        }
        st.pairing_left_ms = st.pairing ? (deadline_us - now_us) / 1000 : 0;
        ble_publish(&st, s, now_us);
        if (s_handles.qual_queue != NULL) {
            /* Timestamp this observation after TX, not the earlier poll. */
            qual_ble_iteration_end(&s_qble, s, esp_timer_get_time());
        }
        vTaskDelay(BR_BLE_TICKS);
    }
}

/* ------------------------------- logger -------------------------------- */

/* ------------------- checked trace transport (T15 repair) ---------------
 * Design choice (DELIVERY.md): with QUAL_TRACE on, runtime_start installs the
 * USB-Serial-JTAG driver and switches the console VFS to it
 * (usb_serial_jtag_vfs_use_driver), so the driver's TX ring buffer is the one
 * owner of the FIFO for console and trace bytes alike. The logger writes every
 * trace frame (QT1, QTX1 and, in this build, the status line) as ONE bounded
 * usb_serial_jtag_write_bytes call: all-or-nothing into the ring buffer, so a
 * frame cannot be split by other console writers, and a 0 return is counted.
 * Only the logger calls br_qtx_*; s_qtx is owned by the logger task. */
#define BR_QTX_RING_BYTES    4096u
#define BR_QTX_TIMEOUT_TICKS pdMS_TO_TICKS(20)
_Static_assert(BR_LINE_MAX < BR_QTX_RING_BYTES, "one frame always fits the TX ring buffer");
_Static_assert(BR_QTX_STATUS_MAX <= BR_LINE_MAX, "QTX1 fits the logger buffer");

static br_qtx_t s_qtx;

static int qtx_usj_write(void *ctx, const void *buf, size_t len)
{
    (void)ctx;
#if BR_QUAL_ENABLED
    return usb_serial_jtag_write_bytes(buf, len, BR_QTX_TIMEOUT_TICKS);
#else
    (void)buf;
    (void)len;
    return -1; /* unreachable: the transport is used only with QUAL_TRACE */
#endif
}

static bool qtx_install(void)
{
#if BR_QUAL_ENABLED
    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    esp_err_t rc;
    cfg.tx_buffer_size = BR_QTX_RING_BYTES;
    rc = usb_serial_jtag_driver_install(&cfg);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "QUAL_TRACE usb_serial_jtag_driver_install failed rc=0x%x", (unsigned)rc);
        return false;
    }
    usb_serial_jtag_vfs_use_driver();
    return true;
#else
    return false;
#endif
}

/* The existing 500 ms status line (unchanged content). With qtx != NULL
 * (QUAL_TRACE only) the same text is sent as a checked frame without the
 * ESP_LOG prefix instead of through ESP_LOGI. */
static void log_status_line(char *line, size_t cap, br_qtx_t *qtx)
{
    {
        rt_axis_snapshot_t ax = {0};
        br_digital_latest_t dl = {0};
        br_status_t bs = {0};
        rt_eval_t ev;
        bool ax_present, dl_present, bs_present;
        int64_t now_us;
        int written;

        ax_present = xQueuePeek(s_handles.axis_mailbox, &ax, 0) == pdTRUE;
        dl_present = xQueuePeek(s_handles.digital_mailbox, &dl, 0) == pdTRUE;
        bs_present = xQueuePeek(s_handles.status_mailbox, &bs, 0) == pdTRUE;
        now_us = esp_timer_get_time();
        rt_evaluate(&ax, ax_present, &dl.snap, dl_present, now_us, &ev);

        written = snprintf(
            line, cap,
            "t=%" PRId64 " AX=%s seq=%" PRIu32
            " ast=%u init=%u/%d eng=%u/%u drv=%d bus=%d sdk=%d adapt=%u/%u"
            " | DG=%s stable=0x%x raw=0x%x en=%d"
            " drop=%" PRIu32 " lseq=%" PRIu32 " ep=%" PRIu32
            " | BLE st=%d init=%u cfg=%d nvs=0x%x ble=%d/%d poll=%d ready=%d gen=%" PRIu32
            " pair=%d left=%" PRId64 " req=%" PRIu32 " begin=%d/%d end=%d/%d"
            " | OWN ph=%u ep=%" PRIu32 " ost=%s tx=%d rc=%d txok=%" PRIu32 " txfail=%" PRIu32
            " ovf=%" PRIu32 " sfail=%" PRIu32 " movr=%" PRIu32 " nack=%" PRIu32 " rearm=%" PRIu32
            " flt=%s n=%" PRIu32 "/%" PRIu32 "/%" PRIu32 "/%" PRIu32 "/%" PRIu32 "/%" PRIu32
            "/%" PRIu32 "/%" PRIu32 "/%" PRIu32 "/%" PRIu32 " latch=%d rx=%" PRIu32
            " old=%" PRIu32 " ign=%" PRIu32 " rm=%s d=%d/%d chord=%" PRIu32 "/%" PRIu32
            " hw=%u/%u/%" PRIu32 "/%u (TX=SDK submission, not delivery)",
            now_us, rt_class_name(ev.axis), ax.sequence,
            (unsigned)ax.owner_state, (unsigned)ax.init_stage, (int)ax.init_result,
            (unsigned)ax.engine_state, (unsigned)ax.engine_fault, (int)ax.driver_status,
            (int)ax.bus_status, (int)ax.sdk_err, (unsigned)ax.adapter_state,
            (unsigned)ax.adapter_fault, rt_class_name(ev.digital),
            (unsigned)dl.snap.stable_mask, (unsigned)dl.snap.raw_mask, ev.digital_enable ? 1 : 0,
            dl.dropped_batches, dl.last_seq, dl.epoch_seen, bs_present ? 1 : 0,
            (unsigned)bs.init_result, (int)bs.config_status, (unsigned)bs.nvs_rc,
            (int)bs.ble_status, (int)bs.ble_sdk_rc, (int)bs.poll_status, bs.ready ? 1 : 0,
            bs.generation, bs.pairing ? 1 : 0, bs.pairing_left_ms, bs.pairing_requests,
            (int)bs.begin_status, (int)bs.begin_rc, (int)bs.end_status, (int)bs.end_rc,
            (unsigned)bs.phase, bs.epoch,
            br_owner_status_name((controller_owner_status)bs.owner_st), (int)bs.last_tx,
            (int)bs.last_sdk_rc, bs.tx_ok, bs.tx_fail, bs.overflow, bs.failed_submit,
            bs.motion_overwrite, bs.neutral_ack, bs.rearm,
            br_fault_name((br_fault_t)bs.last_fault), bs.faults[1], bs.faults[2], bs.faults[3],
            bs.faults[4], bs.faults[5], bs.faults[6], bs.faults[7], bs.faults[8], bs.faults[9],
            bs.faults[10], bs.latched ? 1 : 0, bs.batches_rx, bs.old_epoch, bs.ignored,
            rm_status_name((rm_status_t)bs.rm_status), (int)bs.dx, (int)bs.dy, bs.chord_fire,
            bs.chord_reset, (unsigned)uxTaskGetStackHighWaterMark(s_handles.digital_task),
            (unsigned)uxTaskGetStackHighWaterMark(s_handles.acq_task), bs.ble_hw,
            (unsigned)uxTaskGetStackHighWaterMark(NULL));
        if (written < 0 || (size_t)written >= cap) {
            if (qtx != NULL) {
                /* Counted as a rejected frame: the evidence is invalidated. */
                (void)br_qtx_send(qtx, line, cap, cap, 0u);
            }
            ESP_LOGE(TAG, "DIAGNOSTIC_FORMAT_ERROR required=%d capacity=%u", written,
                     (unsigned)cap);
        } else if (qtx != NULL) {
            (void)br_qtx_send(qtx, line, cap, (size_t)written, 0u);
        } else {
            ESP_LOGI(TAG, "%s", line);
        }
    }
}
_Static_assert(BR_FAULT_COUNT == 11, "logger prints fault counters 1..10");

/* Trace output (logger only). lseq is consecutive per boot from 1; exhaustion
 * stops trace output with one error line (never wraps). */
static void qual_print(char *line, size_t cap, uint32_t *lseq, const br_qrec_t *r,
                       const br_qboot_t *boot, const br_qcnt_t *cnt)
{
    int n;
    uint32_t ls;
    if (*lseq == UINT32_MAX) {
        return;
    }
    ls = ++*lseq;
    if (ls == UINT32_MAX) {
        (void)br_qtx_send(&s_qtx, line, cap, cap, ls); /* sticky failure */
        ESP_LOGE(QTAG, "QUAL_TRACE lseq exhausted; trace output stopped");
        return;
    }
    if (r != NULL) {
        n = br_qual_format_rec(line, cap, ls, r);
    } else if (boot != NULL) {
        n = br_qual_format_boot(line, cap, ls, boot);
    } else {
        n = br_qual_format_cnt(line, cap, ls, cnt);
    }
    if (n < 0) {
        n = br_qual_format_err(line, cap, ls, r != NULL ? r->kind : 0u, r != NULL ? r->ps : 0u);
    }
    if (n >= 0 && (size_t)n < cap && strnlen(line, cap) == (size_t)n) {
        /* Checked frame; a lost frame is counted in s_qtx and leaves an ls gap. */
        (void)br_qtx_send(&s_qtx, line, cap, (size_t)n, ls);
    } else {
        (void)br_qtx_send(&s_qtx, line, cap, cap, ls); /* counted as rejected */
        ESP_LOGE(QTAG, "QUAL_TRACE_FORMAT_ERROR ls=%u", (unsigned)ls);
    }
}

/* QTX1 transport counters, sent immediately before each CNT so the final
 * CNT boundary of a capture is preceded by the cumulative loss state. */
static void qual_print_qtx(char *line, size_t cap)
{
    int n = br_qtx_format_status(&s_qtx, line, cap);
    (void)br_qtx_send(&s_qtx, line, cap, n < 0 ? cap : (size_t)n, 0u);
}

static void qual_print_cnt(char *line, size_t cap, uint32_t *lseq, uint32_t hw)
{
    br_qcnt_t c = {0};
    rt_axis_snapshot_t ax = {0};
    br_digital_latest_t dl = {0};
    br_status_t bs = {0};
    rt_eval_t ev;

    c.dig_present = xQueuePeek(s_handles.qual_dig_loss, &c.dig, 0) == pdTRUE;
    c.ble_present = xQueuePeek(s_handles.qual_ble_loss, &c.ble, 0) == pdTRUE;
    c.axis_present = xQueuePeek(s_handles.axis_mailbox, &ax, 0) == pdTRUE;
    c.digital_present = xQueuePeek(s_handles.digital_mailbox, &dl, 0) == pdTRUE;
    c.status_present = xQueuePeek(s_handles.status_mailbox, &bs, 0) == pdTRUE;
    c.t_us = esp_timer_get_time();
    rt_evaluate(&ax, c.axis_present, &dl.snap, c.digital_present, c.t_us, &ev);
    c.queue_hw = hw;
    c.batch_dropped = dl.dropped_batches;
    c.tx_ok = bs.tx_ok;
    c.tx_fail = bs.tx_fail;
    c.axis_owner_state = ax.owner_state;
    c.adc_pairs = ax.completed_pairs;
    c.adc_skipped = ax.skipped_periods;
    c.adc_age_us = ev.axis_age_us;
    c.adc_hb_age_us = ev.axis_heartbeat_age_us;
    qual_print(line, cap, lseq, NULL, NULL, &c);
}

/* Tracing logger: 10 ms wakes, at most BR_QUAL_DRAIN_MAX records per wake,
 * CNT + the unchanged status line every 500 ms. */
static _Noreturn void qual_logger(char *line, size_t cap)
{
    uint32_t lseq = 0u, wakes = 0u, hw = 0u;
    TickType_t last_wake;
    br_qboot_t b = {
        .t_us = esp_timer_get_time(),
        .press_ms = (uint32_t)s_runtime.pipeline.button.press_ms,
        .release_ms = (uint32_t)s_runtime.pipeline.button.release_ms,
        .gap_ms = (uint32_t)s_runtime.pipeline.button.maximum_gap_ms,
        .tps = (uint32_t)s_runtime.pipeline.encoder.transitions_per_step,
        .invert = (uint32_t)s_runtime.pipeline.encoder.invert,
        .phase_active = (uint32_t)CONTROLLER_OWNER_PHASE_ACTIVE,
        .tx_ok_code = (uint32_t)CTRL_TX_OK,
        .edge_button = (uint32_t)BR_EDGE_BUTTON,
        .edge_encoder = (uint32_t)BR_EDGE_ENCODER,
    };

    br_qtx_init(&s_qtx, qtx_usj_write, NULL);
    qual_print(line, cap, &lseq, NULL, &b, NULL);
    last_wake = xTaskGetTickCount();
    for (;;) {
        unsigned i;
        UBaseType_t waiting;

        (void)xTaskDelayUntil(&last_wake, pdMS_TO_TICKS(BR_QUAL_DRAIN_MS));
        waiting = uxQueueMessagesWaiting(s_handles.qual_queue);
        if ((uint32_t)waiting > hw) {
            hw = (uint32_t)waiting;
        }
        for (i = 0u; i < BR_QUAL_DRAIN_MAX; i++) {
            br_qrec_t r;
            if (xQueueReceive(s_handles.qual_queue, &r, 0) != pdTRUE) {
                break;
            }
            qual_print(line, cap, &lseq, &r, NULL, NULL);
        }
        if (++wakes >= BR_QUAL_COUNTER_WAKES) {
            wakes = 0u;
            log_status_line(line, cap, &s_qtx);
            qual_print_qtx(line, cap);
            qual_print_cnt(line, cap, &lseq, hw);
        }
        last_wake = xTaskGetTickCount(); /* no replay of overdue periods */
    }
}

static void logger_task(void *arg)
{
    char line[BR_LINE_MAX];
    TickType_t last_wake;

    (void)arg;
    wait_release();
    if (s_handles.qual_queue != NULL) {
        qual_logger(line, sizeof line);
    }
    last_wake = xTaskGetTickCount();

    for (;;) {
        (void)xTaskDelayUntil(&last_wake, BR_LOG_PERIOD_TICKS);
        log_status_line(line, sizeof line, NULL);
        last_wake = xTaskGetTickCount(); /* no replay of overdue periods */
    }
}
_Static_assert(BR_QUAL_LINE_MAX <= BR_LINE_MAX, "trace line fits the logger buffer");

/* ------------------------------- startup ------------------------------- */

static void cleanup_before_task_creation(void)
{
    QueueHandle_t q[] = {s_handles.batch_queue, s_handles.digital_mailbox, s_handles.axis_mailbox,
                         s_handles.status_mailbox, s_handles.epoch_mailbox,
                         s_handles.qual_queue, s_handles.qual_dig_loss, s_handles.qual_ble_loss};
    unsigned i;
    for (i = 0u; i < sizeof q / sizeof q[0]; i++) {
        if (q[i] != NULL) {
            vQueueDelete(q[i]);
        }
    }
    if (s_handles.barrier != NULL) {
        vEventGroupDelete(s_handles.barrier);
    }
    s_handles = (br_handles_t){0};
}

static bool runtime_start(void)
{
    s_handles = (br_handles_t){0};
    s_handles.barrier = xEventGroupCreate();
    /* All storage allocated here, before release; none afterwards. */
    s_handles.batch_queue = xQueueCreate(BR_QUEUE_CAPACITY, sizeof(br_batch_t));
    s_handles.digital_mailbox = xQueueCreate(1, sizeof(br_digital_latest_t));
    s_handles.axis_mailbox = xQueueCreate(1, sizeof(rt_axis_snapshot_t));
    s_handles.status_mailbox = xQueueCreate(1, sizeof(br_status_t));
    s_handles.epoch_mailbox = xQueueCreate(1, sizeof(uint32_t));
    if (s_handles.barrier == NULL || s_handles.batch_queue == NULL ||
        s_handles.digital_mailbox == NULL || s_handles.axis_mailbox == NULL ||
        s_handles.status_mailbox == NULL || s_handles.epoch_mailbox == NULL) {
        cleanup_before_task_creation();
        return false;
    }
    if (s_qual_enabled) {
        /* Requested tracing that cannot be allocated fails startup explicitly;
         * it never runs silently untraced. */
        s_handles.qual_queue = xQueueCreate(BR_QUAL_QUEUE_CAPACITY, sizeof(br_qrec_t));
        s_handles.qual_dig_loss = xQueueCreate(1, sizeof(br_qloss_t));
        s_handles.qual_ble_loss = xQueueCreate(1, sizeof(br_qloss_t));
        if (s_handles.qual_queue == NULL || s_handles.qual_dig_loss == NULL ||
            s_handles.qual_ble_loss == NULL) {
            ESP_LOGE(TAG, "QUAL_TRACE requested but its queues could not be created");
            cleanup_before_task_creation();
            return false;
        }
        /* Checked transport or no tracing: never trace through the unchecked
         * no-driver console path. Not uninstalled on later failure (reboot). */
        if (!qtx_install()) {
            cleanup_before_task_creation();
            return false;
        }
        ESP_LOGW(TAG, "QUAL_TRACE ON (diagnostic build; not the ordinary bench image)");
        /* D3 follow-up: from here on the logger's checked frames are the only
         * console output. Ordinary ESP_LOG writers (SDK startup included)
         * could otherwise land between QT1/QTX1/status frames. Not covered:
         * ROM/esp_rom_printf, direct printf, panic/abort output. */
        esp_log_level_set("*", ESP_LOG_NONE);
    }
    /* s_runtime is final here; tasks receive it read-only as their argument. */
    if (xTaskCreate(digital_task, "br_digital", BR_DIGITAL_STACK, (void *)&s_runtime,
                    BR_DIGITAL_PRIORITY, &s_handles.digital_task) != pdPASS ||
        xTaskCreate(acq_task, "br_acquire", BR_ACQ_STACK, NULL, BR_ACQ_PRIORITY,
                    &s_handles.acq_task) != pdPASS ||
        xTaskCreate(ble_task, "br_ble", BR_BLE_STACK, (void *)&s_runtime, BR_BLE_PRIORITY,
                    &s_handles.ble_task) != pdPASS ||
        xTaskCreate(logger_task, "br_logger", BR_LOGGER_STACK, NULL, BR_LOGGER_PRIORITY,
                    &s_handles.logger_task) != pdPASS) {
        /* Created tasks stay blocked at the CLOSED barrier forever; resources
         * are retained (no deletion race). Never released, never retried.
         * No trace will run, so restore ordinary logging for the error. */
        if (s_qual_enabled) {
            esp_log_level_set("*", (esp_log_level_t)CONFIG_LOG_DEFAULT_LEVEL);
        }
        return false;
    }
    (void)xEventGroupSetBits(s_handles.barrier, BR_RELEASE_BIT);
    return true;
}

/* ------------------------------ boot phase ----------------------------- */

/* Upper bound on boot-window iterations (each ~1 ms): a stalled clock can
 * never keep app_main sampling forever. */
#define BR_BOOT_MAX_ITERATIONS 16000u

/* Deconfigures the bootstrap-owned GPIO on every path that does not hand it
 * to the digital task. Result is checked and logged; never retried. */
static void boot_release_gpio(void)
{
    ctrl_gpio_detail d = {.index = CTRL_GPIO_NO_INDEX, .sdk_err = ESP_OK, .rollback_err = ESP_OK};
    ctrl_gpio_status gs = ctrl_gpio_input_deconfigure(&s_gpio, &d);
    if (gs != CTRL_GPIO_OK) {
        ESP_LOGE(TAG, "BOOT gpio deconfigure FAILED st=%d idx=%u sdk=0x%x rb=0x%x (adapter "
                      "FAULTED; reboot required)", (int)gs, (unsigned)d.index,
                 (unsigned)d.sdk_err, (unsigned)d.rollback_err);
    } else {
        ESP_LOGI(TAG, "BOOT gpio deconfigured (released by bootstrap owner)");
    }
}

/* Returns the boot outcome; on BR_BOOT_RUN s_runtime holds the validated
 * stored configuration and s_gpio is configured for handoff. On any other
 * outcome s_gpio is either never configured or must be released by caller
 * (*gpio_configured tells which). */
static br_boot_outcome_t boot_phase(bool *gpio_configured)
{
    br_boot_gesture_t g;
    br_store_detail_t det = {0};
    br_store_status_t save_st = BR_STORE_INVALID_ARGUMENT;
    br_store_status_t load_st = BR_STORE_INVALID_ARGUMENT;
    br_runtime_config_t loaded = {0};
    br_boot_act_t act = BR_BOOT_ACT_NONE;
    ctrl_gpio_detail gd = {.index = CTRL_GPIO_NO_INDEX, .sdk_err = ESP_OK, .rollback_err = ESP_OK};
    ctrl_gpio_status gs;
    esp_err_t nvs;
    uint32_t iterations = 0u;
    bool save_attempted = false;
    br_boot_outcome_t out;

    *gpio_configured = false;
    nvs = nvs_flash_init(); /* bond + profile store; never erased or retried */
    if (nvs != ESP_OK) {
        ESP_LOGE(TAG, "BOOT NVS init failed rc=0x%x; no erase (operator decision)",
                 (unsigned)nvs);
        return BR_BOOT_NVS_INIT_FAILED;
    }
    gs = ctrl_gpio_input_configure(&s_gpio, &s_gpio_config, &gd);
    if (gs != CTRL_GPIO_OK) {
        /* The adapter rolled back what it configured (or is FAULTED). */
        ESP_LOGE(TAG, "BOOT gpio configure failed st=%d idx=%u sdk=0x%x rb=0x%x", (int)gs,
                 (unsigned)gd.index, (unsigned)gd.sdk_err, (unsigned)gd.rollback_err);
        return BR_BOOT_GPIO_FAILED;
    }
    *gpio_configured = true;

    ESP_LOGW(TAG, "BOOT window 8 s: release all controls. Explicit save of profile '%s': "
                  "hold MIDDLE+ENABLE 3 s (LEFT/RIGHT released), then release all.",
             MOTION_PROFILE_LABEL);
    br_boot_gesture_init(&g);
    while (act == BR_BOOT_ACT_NONE && iterations < BR_BOOT_MAX_ITERATIONS) {
        ctrl_gpio_sample smp;
        (void)ctrl_gpio_input_read(&s_gpio, &smp); /* non-OK => valid false */
        act = br_boot_gesture_step(&g, esp_timer_get_time(), smp.valid, smp.active_mask);
        iterations++;
        if (act == BR_BOOT_ACT_NONE) {
            vTaskDelay(BR_STEP_TICKS);
        }
    }
    if (act == BR_BOOT_ACT_NONE) {
        ESP_LOGE(TAG, "BOOT window did not complete in %u iterations", (unsigned)iterations);
        return BR_BOOT_CLOCK_FAULT;
    }

    if (act == BR_BOOT_ACT_SAVE) {
        save_attempted = true;
        save_st = br_store_save(&br_settings_nvs_ops, &s_measured_config, &loaded, &det);
    } else {
        load_st = br_store_load(&br_settings_nvs_ops, &loaded, &det);
    }
    out = br_boot_decide(br_boot_gesture_released(&g), save_attempted, save_st, load_st);
    ESP_LOGW(TAG, "BOOT outcome=%s save=%s load=%s stage=%u sdk=0x%x len=%u env=%u inner=%u "
                  "| gesture st=%u n=%" PRIu32 " cancel=%" PRIu32 " inv=%" PRIu32
                  " back=%" PRIu32 " gap=%" PRIu32 " released=%d",
             br_boot_outcome_name(out), save_attempted ? br_store_status_name(save_st) : "-",
             save_attempted ? "-" : br_store_status_name(load_st), (unsigned)det.stage,
             (unsigned)det.sdk_rc, (unsigned)det.stored_length, (unsigned)det.env,
             (unsigned)det.inner, (unsigned)g.state, g.samples, g.cancels, g.invalid,
             g.backward, g.gaps, br_boot_gesture_released(&g) ? 1 : 0);
    if (out == BR_BOOT_RUN) {
        s_runtime = loaded; /* the only write; before any task exists */
    }
    return out;
}

void app_main(void)
{
    bool gpio_configured = false;
    br_boot_outcome_t boot;

    if (!s_bench_enabled) {
        ESP_LOGI(TAG, "INERT: CONFIG_CONTROLLER_BLE_RUNTIME_BENCH_ENABLE is off; no queue, "
                      "task, GPIO, I2C, NVS or Bluetooth initialization");
        return;
    }
    boot = boot_phase(&gpio_configured);
    if (boot != BR_BOOT_RUN) {
        if (gpio_configured) {
            boot_release_gpio();
        }
        ESP_LOGE(TAG, "%s: BLE, ADC and runtime NOT started; reboot required to retry",
                 boot == BR_BOOT_CALIBRATION_REQUIRED ? "CALIBRATION_REQUIRED"
                                                      : br_boot_outcome_name(boot));
        return;
    }
    if (!runtime_start()) {
        /* Created tasks (if any) wait forever at the closed barrier and never
         * touch s_gpio, so the bootstrap owner still owns it. */
        boot_release_gpio();
        ESP_LOGE(TAG, "startup creation failed; barrier not released, nothing started");
        return;
    }
    /* s_gpio now belongs to the digital task; app_main does not touch it. */
    ESP_LOGW(TAG, "PRIVATE TEST identity VID 0x1209 PID 0x0001 (pid.codes, not unique, "
                  "in-house test only). Name DeskCtrl-Test. No advertising until the "
                  "LEFT+RIGHT+ENABLE 2 s chord is held and fully released.");
}
