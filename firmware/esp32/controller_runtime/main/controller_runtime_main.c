/*
 * controller_runtime_main.c - CONTROLLER-RUNTIME-20OCT (K4/K7/K8).
 *
 * Standalone ESP32-S3 USB Serial/JTAG raw-input diagnostic. Three task owners:
 *   digital  (priority 3, ~1 ms poll): ONLY caller of ctrl_gpio_input_* and
 *            input_pipeline_*; owns the GPIO adapter and pipeline objects.
 *   acquire  (priority 2, ~1 ms steps): ONLY caller of joystick_i2c_adapter_*
 *            and joystick_acq_* (including get_pair); owns adapter/engine/dev.
 *   logger   (priority 1, 500 ms): peeks copies from both length-one mailboxes,
 *            classifies them with the pure policy at its own clock read, logs.
 *   preview  (priority 2, ~20 ms delay; MOTION-PREVIEW-20OCT): peeks copies of
 *            both mailboxes, reads esp_timer_get_time once, runs rm_step with
 *            the compiled motion_profile.h and overwrites a length-one preview
 *            mailbox read only by the logger. Never logs. Output is a PREVIEW
 *            step delta for the serial log only: no HID/BLE/mouse report is
 *            built, queued or emitted.
 * Priorities, stacks and periods are design choices; no scheduling behaviour
 * has been observed. Producers never log; the logger holds no lock.
 *
 * INERT BY DEFAULT: unless CONFIG_CONTROLLER_RUNTIME_BENCH_ENABLE=y (root only,
 * after hardware release), app_main logs once and returns without creating
 * any queue/task or touching any peripheral. The enabled path is ordinary C
 * and is compiled and linked in both configurations.
 *
 * Pins are this reviewed software profile's design allocation, not a claim
 * about current wiring: I2C port 0, SDA GPIO1, SCL GPIO2, reviewed mask 0x6,
 * address 0x48, 100 kHz, external pull-ups only; digital GPIO4..9 exactly as
 * firmware/esp32/input_integration (allowed mask 0x3F0).
 */
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "ads1115.h"
#include "ctrl_gpio_input.h"
#include "input_pipeline.h"
#include "joystick_acquisition.h"
#include "joystick_i2c_adapter.h"
#include "motion_profile.h"
#include "runtime_motion.h"
#include "runtime_snapshot.h"

/* ---- Build guards: SDK, target, console, tick, radio, RTOS APIs. ---- */
#if ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(5, 5, 5)
#error "controller_runtime is pinned to ESP-IDF v5.5.5"
#endif
#if !defined(CONFIG_IDF_TARGET_ESP32S3) || !CONFIG_IDF_TARGET_ESP32S3
#error "controller_runtime targets ESP32-S3 only"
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
#if defined(CONFIG_BT_ENABLED) && CONFIG_BT_ENABLED
#error "Bluetooth must not be enabled in controller_runtime"
#endif
#if defined(CONFIG_ESP_WIFI_ENABLED) && CONFIG_ESP_WIFI_ENABLED
#error "Wi-Fi must not be enabled in controller_runtime"
#endif
#if !INCLUDE_vTaskSuspend || !INCLUDE_vTaskDelete || !INCLUDE_xTaskDelayUntil || \
    !INCLUDE_uxTaskGetStackHighWaterMark
#error "required FreeRTOS task APIs are not enabled in this configuration"
#endif

#if defined(CONFIG_CONTROLLER_RUNTIME_BENCH_ENABLE) && CONFIG_CONTROLLER_RUNTIME_BENCH_ENABLE
#define RT_BENCH_ENABLED 1
#else
#define RT_BENCH_ENABLED 0
#endif

_Static_assert(INPUT_PIPELINE_BIT_LEFT == CTRL_GPIO_IN_LEFT, "left bit");
_Static_assert(INPUT_PIPELINE_BIT_RIGHT == CTRL_GPIO_IN_RIGHT, "right bit");
_Static_assert(INPUT_PIPELINE_BIT_MIDDLE == CTRL_GPIO_IN_MIDDLE, "middle bit");
_Static_assert(INPUT_PIPELINE_BIT_ENABLE == CTRL_GPIO_IN_ENABLE, "enable bit");
_Static_assert(INPUT_PIPELINE_BIT_ENC_A == CTRL_GPIO_IN_ENC_A, "encoder A bit");
_Static_assert(INPUT_PIPELINE_BIT_ENC_B == CTRL_GPIO_IN_ENC_B, "encoder B bit");
_Static_assert(JOYSTICK_I2C_FAULT_NONE == 0 && ESP_OK == 0,
               "pure snapshot policy zero means no adapter/SDK error");

/* Design choices (bytes, ESP-IDF xTaskCreate stack units). Checked against
 * the port minimum at compile time and reported as high-water marks. */
#define RT_DIGITAL_STACK 3072u
#define RT_ACQ_STACK     4096u
#define RT_LOGGER_STACK  6144u
/* Preview design allocation: two snapshot copies, rm_state_t and rm_output_t
 * (each well under 512 bytes) plus pure-call depth; no formatting or logging
 * in this task. Reported as high-water mark pvhw in the logger line. */
#define RT_PREVIEW_STACK 4096u
_Static_assert(RT_DIGITAL_STACK >= configMINIMAL_STACK_SIZE, "digital stack");
_Static_assert(RT_ACQ_STACK >= configMINIMAL_STACK_SIZE, "acquisition stack");
_Static_assert(RT_LOGGER_STACK >= configMINIMAL_STACK_SIZE, "logger stack");
_Static_assert(RT_PREVIEW_STACK >= configMINIMAL_STACK_SIZE, "preview stack");

#define RT_DIGITAL_PRIORITY 3u
#define RT_ACQ_PRIORITY     2u
#define RT_LOGGER_PRIORITY  1u
#define RT_PREVIEW_PRIORITY 2u
_Static_assert(RT_DIGITAL_PRIORITY < configMAX_PRIORITIES, "priority range");

#define RT_STEP_TICKS         pdMS_TO_TICKS(1)
#define RT_LOG_PERIOD_TICKS   pdMS_TO_TICKS(500)
/* Nominal delay only; rm_step uses the measured esp_timer delta. vTaskDelay
 * (not DelayUntil) so a late task never runs catch-up steps. */
#define RT_PREVIEW_TICKS      pdMS_TO_TICKS(20)
_Static_assert(pdMS_TO_TICKS(1) == 1, "1 ms must be one tick");
_Static_assert(pdMS_TO_TICKS(20) == 20, "20 ms preview delay");

/* Requested per-transfer wait budget (design budget, NOT an end-to-end bound;
 * see joystick_i2c_adapter.h TIMEOUT MEANING and open question JA-H3). */
#define RT_I2C_TRANSFER_TIMEOUT_MS 5
_Static_assert(RT_I2C_TRANSFER_TIMEOUT_MS > 0 &&
                   RT_I2C_TRANSFER_TIMEOUT_MS <= JOYSTICK_I2C_MAX_TRANSFER_TIMEOUT_MS,
               "transfer budget range");

#define RT_RELEASE_BIT ((EventBits_t)1u)
#define RT_LINE_MAX    1024u

static const char *TAG = "controller_runtime";

/* Read through a volatile so the enabled path stays linked when the value is
 * 0 (no #if around the startup code). */
static volatile const bool s_bench_enabled = (RT_BENCH_ENABLED != 0);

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

/* Existing input_integration settings (trial design values, not calibration). */
static const input_pipeline_config s_pipeline_config = {
    .button = {.press_ms = 10u, .release_ms = 10u, .maximum_gap_ms = 20u},
    .encoder = {.transitions_per_step = 4u, .invert = 0u},
};

static const joystick_i2c_config_t s_i2c_config = {
    .port = 0,
    .sda_gpio = 1,
    .scl_gpio = 2,
    .reviewed_pin_mask = 0x6u,
    .addr7 = 0x48u,
    .transfer_timeout_ms = RT_I2C_TRANSFER_TIMEOUT_MS,
    /* Reached only when root enabled the bench after hardware release. */
    .electrical_reviewed = (RT_BENCH_ENABLED != 0),
};

/* Startup handles; written by app_main before release, then read-only. */
typedef struct {
    EventGroupHandle_t barrier;
    QueueHandle_t axis_mailbox;
    QueueHandle_t digital_mailbox;
    QueueHandle_t preview_mailbox;
    TaskHandle_t digital_task;
    TaskHandle_t acq_task;
    TaskHandle_t logger_task;
    TaskHandle_t preview_task;
} rt_handles_t;

/* Compiled profile; UNAVAILABLE by default (motion_profile.h). */
static const rm_profile_t s_motion_profile = MOTION_PROFILE_INITIALIZER;

static rt_handles_t s_handles;

static void wait_release(void)
{
    /* No timeout: an unreleased barrier means startup failed; never proceed. */
    while ((xEventGroupWaitBits(s_handles.barrier, RT_RELEASE_BIT, pdFALSE, pdTRUE,
                                portMAX_DELAY) & RT_RELEASE_BIT) == 0u) {
    }
}

/* A failed owner cannot resume into a partially initialized path. */
static _Noreturn void stop_owner(void)
{
    for (;;) {
        vTaskSuspend(NULL);
    }
}
/* ---------------------------- digital owner ---------------------------- */

static void digital_task(void *arg)
{
    ctrl_gpio_input gpio = {0};
    input_pipeline pipeline;
    rt_digital_snapshot_t snap = {0};
    ctrl_gpio_detail detail;
    input_pipeline_status pst;
    ctrl_gpio_status gst;

    (void)arg;
    wait_release();

    pst = input_pipeline_init(&pipeline, &s_pipeline_config);
    if (pst != INPUT_PIPELINE_OK) {
        rt_digital_mark_init_failed(&snap, RT_DIGITAL_STAGE_PIPELINE_INIT, (int32_t)pst,
                                    esp_timer_get_time());
        (void)xQueueOverwrite(s_handles.digital_mailbox, &snap);
        stop_owner();
    }
    gst = ctrl_gpio_input_configure(&gpio, &s_gpio_config, &detail);
    if (gst != CTRL_GPIO_OK) {
        /* The adapter already rolled back the pins it touched. */
        rt_digital_mark_init_failed(&snap, RT_DIGITAL_STAGE_GPIO_CONFIGURE, (int32_t)gst,
                                    esp_timer_get_time());
        snap.sdk_err = (int32_t)detail.sdk_err;
        snap.rollback_err = (int32_t)detail.rollback_err;
        (void)xQueueOverwrite(s_handles.digital_mailbox, &snap);
        stop_owner();
    }

    for (;;) {
        ctrl_gpio_sample sample;
        int64_t now_us;
        int64_t now_ms;

        (void)ctrl_gpio_input_read(&gpio, &sample); /* non-OK => valid false */
        now_us = esp_timer_get_time();
        /* Negative clock stays negative (C division rounds -1 us to 0). */
        now_ms = now_us < 0 ? -1 : now_us / 1000;
        pst = input_pipeline_step(&pipeline, now_ms, sample.valid, sample.active_mask);
        rt_digital_fill_from_pipeline(&snap, &pipeline, pst, sample.valid, now_us);
        (void)xQueueOverwrite(s_handles.digital_mailbox, &snap);
        vTaskDelay(RT_STEP_TICKS);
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

/* Publish an init failure, release the bus if this owner holds it (single
 * cleanup attempt, no retry), then stop this owner permanently. */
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
    /* Exactly one explicit restart; a clock fault here leaves state FAULT and
     * is published below as an engine fault (no retry). */
    ar = joystick_acq_restart(&acq);
    if (ar != JOYSTICK_ACQ_OK) {
        acq_fail(&snap, &adapter, RT_AXIS_STAGE_RESTART, (int32_t)ar);
    }

    for (;;) {
        joystick_acq_pair_t pair;
        joystick_acq_step_t step;
        int64_t now = 0;
        int64_t due = 0;
        TickType_t wait = RT_STEP_TICKS;

        step = joystick_acq_step(&acq);
        if (step == JOYSTICK_ACQ_STEP_PAIR_PUBLISHED) {
            rt_sat_inc_u32(&snap.completed_pairs);
        }
        if (!joystick_i2c_adapter_now64(&adapter, &now)) {
            /* Sticky adapter clock fault: publish invalid and stop. */
            joystick_acq_pair_t none = {0};
            rt_axis_fill_from_engine(&snap, &acq, &none, snap.published_us);
            snap.owner_state = RT_OWNER_FAULTED;
            snap.init_stage = RT_AXIS_STAGE_CLOCK;
            axis_copy_adapter(&snap, &adapter);
            (void)xQueueOverwrite(s_handles.axis_mailbox, &snap);
            stop_owner();
        }
        (void)joystick_acq_get_pair(&acq, now, &pair);
        rt_axis_fill_from_engine(&snap, &acq, &pair, now);
        axis_copy_adapter(&snap, &adapter);
        (void)xQueueOverwrite(s_handles.axis_mailbox, &snap);

        if (acq.state == JOYSTICK_ACQ_STATE_FAULT) {
            /* Sticky; no restart, reset or bus recovery. Bus stays owned and
             * idle by this suspended owner; the fault snapshot remains. */
            stop_owner();
        }
        /* next_due only in IDLE; conversion groups are stepped every tick.
         * Waits are capped at one period so heartbeats continue. */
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

/* ---------------------------- preview owner ---------------------------- */

/* ONLY caller of rm_step and owner of the rm_state_t. No logging here. */
static void preview_task(void *arg)
{
    rm_state_t state;

    (void)arg;
    wait_release();
    rm_init(&state);

    for (;;) {
        rt_axis_snapshot_t ax = {0};
        rt_digital_snapshot_t dg = {0};
        rm_output_t out;
        bool ax_present;
        bool dg_present;
        int64_t now_us;

        /* Copies first, then one consumer clock read (same order as the
         * logger), so a copied snapshot is never newer than now_us. */
        ax_present = xQueuePeek(s_handles.axis_mailbox, &ax, 0) == pdTRUE;
        dg_present = xQueuePeek(s_handles.digital_mailbox, &dg, 0) == pdTRUE;
        now_us = esp_timer_get_time();
        (void)rm_step(&state, &s_motion_profile, &ax, ax_present, &dg, dg_present, now_us,
                      &out);
        /* Latest-only: an unread item is replaced, never accumulated. */
        (void)xQueueOverwrite(s_handles.preview_mailbox, &out);
        vTaskDelay(RT_PREVIEW_TICKS);
    }
}

/* ------------------------------- logger -------------------------------- */

static void logger_task(void *arg)
{
    char line[RT_LINE_MAX];
    TickType_t last_wake;

    (void)arg;
    wait_release();
    last_wake = xTaskGetTickCount();

    for (;;) {
        rt_axis_snapshot_t ax = {0};
        rt_digital_snapshot_t dg = {0};
        rm_output_t pv = {0};
        rt_eval_t ev;
        bool ax_present;
        bool dg_present;
        bool pv_present;
        int64_t now_us;
        int64_t pv_age_us;
        rm_pv_class_t pv_class;
        bool pv_show;

        (void)xTaskDelayUntil(&last_wake, RT_LOG_PERIOD_TICKS);
        /* Copies first, then one consumer clock read; presence alone never
         * makes data current. */
        ax_present = xQueuePeek(s_handles.axis_mailbox, &ax, 0) == pdTRUE;
        dg_present = xQueuePeek(s_handles.digital_mailbox, &dg, 0) == pdTRUE;
        pv_present = xQueuePeek(s_handles.preview_mailbox, &pv, 0) == pdTRUE;
        now_us = esp_timer_get_time();
        rt_evaluate(&ax, ax_present, &dg, dg_present, now_us, &ev);
        /* The logger only SAMPLES the preview owner's latest step; it never
         * integrates motion. A queued item is shown with values only when it
         * is CURRENT at this clock read (age <= 40 ms and inputs fresh and
         * enabled now); otherwise normalized/delta print as zero. */
        pv_class = rm_preview_classify(&pv, pv_present, now_us, &ev, &pv_age_us);
        pv_show = pv_class == RM_PV_CURRENT;

        int written = snprintf(
            line, sizeof line,
            "t=%" PRId64 " AX=%s xy=%d/%d seq=%" PRIu32 " age=%" PRId64 " hb=%" PRId64
            " xs=%" PRId64 " yd=%" PRId64 " eng=%u flt=%s drv=%s i2c=%u/%u bus=%d sdk=%d"
            " init=%u/%d/%d pairs=%" PRIu32 " skip=%" PRIu32 " pub=%" PRIu32
            " | DG=%s age=%" PRId64 " st=%d stable=0x%x armed=0x%x en=%d"
            " press=%" PRIu32 "/%" PRIu32 "/%" PRIu32 "/%" PRIu32
            " rel=%" PRIu32 "/%" PRIu32 "/%" PRIu32 "/%" PRIu32 " enc=%" PRId32
            " encinv=%" PRIu32 " gap=%" PRIu32 " time=%" PRIu32 " inv=%" PRIu32
            " core=%" PRIu32 " dt=%" PRIu64 "/%" PRIu64 " init=%u/%d"
            " | combined=%d hw=%u/%u/%u"
            " | PREVIEW_NO_HID pv=%s pvage=%" PRId64 " pvst=%s pvseq=%" PRIu32
            " norm=%d/%d step_d=%d/%d el=%" PRIu32 " cal=%d map=%d profile=%s"
            " steps=%" PRIu32 " resets=%" PRIu32 " pvhw=%u",
            now_us, rt_class_name(ev.axis), (int)ax.x_code, (int)ax.y_code, ax.sequence,
            ev.axis_age_us, ev.axis_heartbeat_age_us, ax.x_start_us, ax.y_done_us,
            (unsigned)ax.engine_state,
            joystick_acq_fault_name((joystick_acq_fault_t)ax.engine_fault),
            ads1115_status_name((ads1115_status_t)ax.driver_status),
            (unsigned)ax.adapter_state, (unsigned)ax.adapter_fault, (int)ax.bus_status,
            (int)ax.sdk_err, (unsigned)ax.init_stage, (int)ax.init_result,
            (int)ax.cleanup_result, ax.completed_pairs, ax.skipped_periods,
            ax.publish_count, rt_class_name(ev.digital), ev.digital_age_us,
            (int)dg.step_status, (unsigned)dg.stable_mask, (unsigned)dg.armed_mask,
            ev.digital_enable ? 1 : 0, dg.press_count[0], dg.press_count[1],
            dg.press_count[2], dg.press_count[3], dg.release_count[0], dg.release_count[1],
            dg.release_count[2], dg.release_count[3], dg.encoder_total,
            dg.encoder_invalid_count, dg.gap_fault_count, dg.time_fault_count,
            dg.input_invalid_count, dg.core_error_count, dg.last_elapsed_ms,
            dg.max_elapsed_ms, (unsigned)dg.init_stage, (int)dg.init_result,
            ev.combined_enable ? 1 : 0,
            (unsigned)uxTaskGetStackHighWaterMark(s_handles.digital_task),
            (unsigned)uxTaskGetStackHighWaterMark(s_handles.acq_task),
            (unsigned)uxTaskGetStackHighWaterMark(NULL), rm_pv_name(pv_class), pv_age_us,
            pv_present ? rm_status_name(pv.status) : "NONE",
            pv_show ? pv.sequence : (uint32_t)0, pv_show ? (int)pv.norm_x : 0,
            pv_show ? (int)pv.norm_y : 0, pv_show ? (int)pv.dx : 0, pv_show ? (int)pv.dy : 0,
            pv_show ? pv.elapsed_ms : (uint32_t)0, s_motion_profile.calibration_valid ? 1 : 0,
            s_motion_profile.mapping_valid ? 1 : 0, MOTION_PROFILE_LABEL, pv.step_count,
            pv.reset_count, (unsigned)uxTaskGetStackHighWaterMark(s_handles.preview_task));
        if (written < 0 || (size_t)written >= sizeof line) {
            ESP_LOGE(TAG, "DIAGNOSTIC_FORMAT_ERROR required=%d capacity=%u",
                     written, (unsigned)sizeof line);
        } else {
            ESP_LOGI(TAG, "%s", line);
        }
        /* Logging may block on USB. Do not replay overdue log periods. */
        last_wake = xTaskGetTickCount();
    }
}

/* ------------------------------- startup ------------------------------- */

static void cleanup_before_task_creation(void)
{
    /* Called only before any task exists, so no cross-core user of objects. */
    if (s_handles.axis_mailbox != NULL) {
        vQueueDelete(s_handles.axis_mailbox);
    }
    if (s_handles.digital_mailbox != NULL) {
        vQueueDelete(s_handles.digital_mailbox);
    }
    if (s_handles.preview_mailbox != NULL) {
        vQueueDelete(s_handles.preview_mailbox);
    }
    if (s_handles.barrier != NULL) {
        vEventGroupDelete(s_handles.barrier);
    }
    s_handles = (rt_handles_t){0};
}

static bool runtime_start(void)
{
    s_handles = (rt_handles_t){0};
    s_handles.barrier = xEventGroupCreate();
    s_handles.axis_mailbox = xQueueCreate(1, sizeof(rt_axis_snapshot_t));
    s_handles.digital_mailbox = xQueueCreate(1, sizeof(rt_digital_snapshot_t));
    s_handles.preview_mailbox = xQueueCreate(1, sizeof(rm_output_t));
    if (s_handles.barrier == NULL || s_handles.axis_mailbox == NULL ||
        s_handles.digital_mailbox == NULL || s_handles.preview_mailbox == NULL) {
        cleanup_before_task_creation();
        return false;
    }
    if (xTaskCreate(digital_task, "rt_digital", RT_DIGITAL_STACK, NULL, RT_DIGITAL_PRIORITY,
                    &s_handles.digital_task) != pdPASS ||
        xTaskCreate(acq_task, "rt_acquire", RT_ACQ_STACK, NULL, RT_ACQ_PRIORITY,
                    &s_handles.acq_task) != pdPASS ||
        xTaskCreate(logger_task, "rt_logger", RT_LOGGER_STACK, NULL, RT_LOGGER_PRIORITY,
                    &s_handles.logger_task) != pdPASS ||
        xTaskCreate(preview_task, "rt_preview", RT_PREVIEW_STACK, NULL, RT_PREVIEW_PRIORITY,
                    &s_handles.preview_task) != pdPASS) {
        /* Some created tasks may already be running on another CPU while
         * entering the barrier. Retain these bounded startup resources with
         * the barrier CLOSED; no concurrent deletion/lifetime race. This
         * one-shot startup is not retried and no owner touches hardware. */
        return false;
    }
    /* Every creation succeeded: release all owners together. */
    (void)xEventGroupSetBits(s_handles.barrier, RT_RELEASE_BIT);
    return true;
}

void app_main(void)
{
    if (!s_bench_enabled) {
        ESP_LOGI(TAG, "INERT: CONFIG_CONTROLLER_RUNTIME_BENCH_ENABLE is off; "
                      "no queue, task, GPIO or I2C initialization");
        return;
    }
    if (!runtime_start()) {
        ESP_LOGE(TAG, "startup creation failed; barrier not released, nothing started");
        return;
    }
    ESP_LOGI(TAG, "released: digital GPIO4-9 p%u, acquire I2C0 SDA1/SCL2 0x48 p%u, logger p%u",
             (unsigned)RT_DIGITAL_PRIORITY, (unsigned)RT_ACQ_PRIORITY,
             (unsigned)RT_LOGGER_PRIORITY);
    ESP_LOGI(TAG, "preview p%u ~20 ms, PREVIEW ONLY (no HID/BLE/mouse output), profile %s",
             (unsigned)RT_PREVIEW_PRIORITY, MOTION_PROFILE_LABEL);
}

