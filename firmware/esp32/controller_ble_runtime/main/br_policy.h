/*
 * br_policy.h - BLE-RUNTIME-20OCT pure integration policy (K4/K7/K8).
 *
 * Pure C17: no SDK include, no allocation, no clock read, no logging. Linked
 * by the ESP-IDF app and by the native tests. It composes the EXISTING cores
 * unchanged (linked in place): input_pipeline (read only), runtime_snapshot
 * classification, runtime_motion rm_step (axes + motion), controller_owner
 * and the ctrl_owner_bridge from ctrl_ble_core. Nothing here is a BLE claim.
 *
 * Producer (digital task only, br_producer_*): called once per pipeline poll
 * (~1 ms) with the pipeline it owns. It compares the previous accepted poll's
 * stable mask and press/release counters with the current poll and emits ONE
 * timestamped batch of the changes observed in that poll, in the fixed order
 * LEFT, RIGHT, MIDDLE, ENABLE, encoder (observed poll order, not a claim about
 * physical simultaneity). A pipeline fault/reset or any counter step that is
 * not exactly one edge produces a FAULT batch and drops the baseline; a
 * release is never synthesized. Batches carry a producer-wide sequence
 * (1.., consecutive, exhausted => no further batches) and the app epoch the
 * producer last read from the owner's control mailbox. No batch is emitted
 * while that epoch is 0 (owner not started).
 *
 * Session (BLE owner task only, br_session_*): owns controller_owner, the
 * bridge, the rm_state_t and the pairing chord. Rules:
 *  - Every received batch is sequence-checked (gap => loss fault). Batches of
 *    an older epoch are discarded without fault. Current-epoch batches older
 *    than BR_EVENT_MAX_AGE_US (strict >) or from the future fault.
 *  - Edges act only in AWAITING_REARM (rearm detection) and ACTIVE (output).
 *  - Entering AWAITING_REARM (neutral acknowledged) starts a new epoch. Rearm
 *    needs: a fresh current-epoch snapshot with all four controls released
 *    (stable and raw) recorded at producer sequence S, then a current-epoch
 *    ENABLE press with sequence > S and no other press in between.
 *  - ACTIVE: LEFT/RIGHT/MIDDLE edges -> controller_owner_push_button; encoder
 *    step -> push_wheel(+-1); ENABLE release -> mailbox cleared (post 0,0)
 *    and motion state reset BEFORE any later edge is pushed.
 *  - Motion: rm_step only while bridge ready, owner ACTIVE, edge-derived
 *    ENABLE down and the copied snapshot's raw ENABLE and movement_enable.
 *    Any other iteration resets rm_state_t (rm_init) and posts (0,0).
 *  - Input fault, stale/absent/non-fresh snapshot while ACTIVE, gap, dropped
 *    batch counter change, owner overflow/invalid event, submit failure and
 *    readiness/generation loss: owner fault (when connected), new epoch,
 *    motion reset, rearm state cleared. Counter saturation, producer sequence
 *    or epoch exhaustion latch input permanently (no rearm until reboot).
 */
#ifndef BR_POLICY_H
#define BR_POLICY_H

#include <stdbool.h>
#include <stdint.h>

#include "controller_owner.h"
#include "ctrl_ble_core.h"
#include "input_pipeline.h"
#include "runtime_motion.h"
#include "runtime_snapshot.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Design choices (first trial; not measured). */
#define BR_QUEUE_CAPACITY      32u      /* producer -> owner batches            */
#define BR_DRAIN_MAX           32u      /* batches handled per owner iteration  */
#define BR_SERVICE_MAX         4u       /* bridge submissions per iteration     */
#define BR_OWNER_QUEUE         16u      /* controller_owner discrete capacity   */
#define BR_EVENT_MAX_AGE_US    100000   /* batch age limit, inclusive           */
#define BR_CHORD_HOLD_US       2000000  /* LEFT+RIGHT+ENABLE hold               */
#define BR_CHORD_MAX_GAP_US    100000   /* max interval between chord samples   */
#define BR_PAIRING_WINDOW_MS   60000u
#define BR_BATCH_EDGES_MAX     5u
_Static_assert(BR_OWNER_QUEUE <= CONTROLLER_OWNER_QUEUE_MAX, "owner capacity");

#define BR_MASK_LEFT   (1u << INPUT_PIPELINE_BIT_LEFT)
#define BR_MASK_RIGHT  (1u << INPUT_PIPELINE_BIT_RIGHT)
#define BR_MASK_MIDDLE (1u << INPUT_PIPELINE_BIT_MIDDLE)
#define BR_MASK_ENABLE (1u << INPUT_PIPELINE_BIT_ENABLE)
#define BR_MASK_CONTROLS 0x0Fu
#define BR_CHORD_MASK  (BR_MASK_LEFT | BR_MASK_RIGHT | BR_MASK_ENABLE)

#define BR_EDGE_BUTTON  1u /* index = INPUT_PIPELINE_BIT_*, value 1 press / 0 release */
#define BR_EDGE_ENCODER 2u /* index 0, value +-1 (pipeline encoder_total delta)       */

#define BR_BATCH_FAULT 0x01u /* pipeline fault/reset or counter anomaly; baseline dropped */

typedef struct {
    uint8_t kind, index;
    int8_t value;
} br_edge_t;

typedef struct {
    uint32_t seq;      /* producer-wide, starts at 1, consecutive     */
    uint32_t epoch;    /* control-mailbox epoch read for this poll    */
    int64_t sample_us; /* producer clock read of this poll           */
    uint8_t flags;     /* BR_BATCH_*                                  */
    uint8_t count;     /* edges used, 0..BR_BATCH_EDGES_MAX           */
    br_edge_t edges[BR_BATCH_EDGES_MAX];
} br_batch_t;

/* Latest digital snapshot plus producer counters (length-one mailbox). The
 * dropped counter lives here, independent of the queue, so a full queue can
 * never hide loss. */
typedef struct {
    rt_digital_snapshot_t snap;
    uint32_t dropped_batches; /* saturating; queue send refused            */
    uint32_t last_seq;        /* last sequence assigned (0 = none)         */
    uint32_t epoch_seen;      /* epoch read in the poll of this snapshot   */
    bool seq_exhausted;       /* producer can never emit again             */
} br_digital_latest_t;

typedef struct {
    bool have_prev;
    uint8_t prev_stable;
    uint32_t prev_press[INPUT_PIPELINE_BUTTON_COUNT];
    uint32_t prev_release[INPUT_PIPELINE_BUTTON_COUNT];
    int32_t prev_encoder;
    uint32_t next_seq; /* 1.. ; 0 after exhaustion */
    bool exhausted;
} br_producer_t;

void br_producer_init(br_producer_t *p);
/* true => *out holds a batch to send. Never emits while epoch == 0. */
bool br_producer_step(br_producer_t *p, const input_pipeline *pl, input_pipeline_status pst,
                      int64_t sample_us, uint32_t epoch, br_batch_t *out);
/* Saturating send-failure accounting and latest-snapshot completion. */
void br_producer_fill_latest(const br_producer_t *p, br_digital_latest_t *latest,
                             uint32_t epoch_seen);

/* ---- pairing chord ---- */
#define BR_CHORD_IDLE         0u
#define BR_CHORD_HOLDING      1u
#define BR_CHORD_WAIT_RELEASE 2u

typedef struct {
    uint8_t state;
    bool have_last;
    int64_t start_us, last_us;
    uint32_t reset_count, fire_count;
} br_chord_t;

void br_chord_reset(br_chord_t *c);
/* eligible = adapter ready to begin pairing (not ready, no window, started).
 * Returns true exactly once per completed gesture (hold >= 2 s observed
 * continuously on fresh snapshots, then all four controls released). */
bool br_chord_step(br_chord_t *c, const br_digital_latest_t *dl, bool present,
                   int64_t now_us, bool eligible);

/* ---- session ---- */
typedef enum {
    BR_FAULT_NONE = 0,
    BR_FAULT_INPUT,        /* FAULT batch / malformed edge               */
    BR_FAULT_GAP,          /* missing batch sequence                     */
    BR_FAULT_DROPPED,      /* producer dropped-batch counter changed     */
    BR_FAULT_STALE_EVENT,  /* batch age > BR_EVENT_MAX_AGE_US or future  */
    BR_FAULT_NOT_FRESH,    /* digital/axis not FRESH while ACTIVE        */
    BR_FAULT_OVERFLOW,     /* controller_owner queue overflow            */
    BR_FAULT_OWNER_REJECT, /* owner INVALID_EVENT / unexpected status    */
    BR_FAULT_SUBMIT,       /* transport submission failed                */
    BR_FAULT_LINK,         /* readiness or generation lost               */
    BR_FAULT_LATCHED,      /* saturation/exhaustion; permanent           */
    BR_FAULT_COUNT
} br_fault_t;

typedef struct {
    controller_owner owner;
    ctrl_owner_bridge bridge;
    rm_state_t motion;
    br_chord_t chord;
    uint32_t epoch;           /* >= 1 after init                           */
    uint32_t expected_seq;    /* next producer sequence                    */
    uint32_t dropped_seen;
    bool latched;             /* permanent input fail-closed               */
    uint8_t last_phase;
    bool released_seen;
    uint32_t released_seq;
    uint8_t buttons;          /* edge-derived mouse mask while ACTIVE      */
    bool enable_down;         /* edge-derived ENABLE while ACTIVE          */
    bool motion_running;      /* rm_step was gated in last iteration       */
    rm_status_t last_rm;
    int16_t last_dx, last_dy;
    br_fault_t last_fault;
    uint32_t fault_count[BR_FAULT_COUNT];
    uint32_t batches_rx, batches_old_epoch, batches_ignored;
    uint32_t tx_ok, neutral_ack, rearm_count;
    controller_owner_status last_owner_st;
} br_session_t;

/* tx must be the actual transport (ctrl_ble_hid_send on target); NULL fails. */
controller_owner_status br_session_init(br_session_t *s, ctrl_tx_fn tx, void *ctx);
/* Applies an adapter transition through ctrl_owner_bridge_apply. */
controller_owner_status br_session_apply_link(br_session_t *s, const ctrl_ble_transition *t);
/* Start a new epoch (e.g. at begin_pairing); clears rearm state. */
void br_session_new_epoch(br_session_t *s);
/* One received batch, at consumer time now_us (read after the copies). */
void br_session_on_batch(br_session_t *s, const br_batch_t *b, int64_t now_us);
/* Latest copies; runs freshness faults, released observation and motion. */
void br_session_on_latest(br_session_t *s, const rm_profile_t *profile,
                          const br_digital_latest_t *dl, bool dl_present,
                          const rt_axis_snapshot_t *ax, bool ax_present, int64_t now_us);
/* Up to BR_SERVICE_MAX bridge submissions; stops at the first non-OK. */
void br_session_service(br_session_t *s);
uint8_t br_session_phase(const br_session_t *s);

const char *br_fault_name(br_fault_t f);
const char *br_owner_status_name(controller_owner_status st);

/* BLE owner startup classification (pure): nvs_rc 0 = ESP_OK, nonzero =
 * explicit failure (no erase, no retry). */
#define BR_INIT_OK          0u
#define BR_INIT_CONFIG      1u
#define BR_INIT_NVS         2u
#define BR_INIT_BLE         3u
#define BR_INIT_BRIDGE      4u
uint8_t br_init_classify(int config_status, int nvs_rc, int ble_status, int bridge_status);

#ifdef __cplusplus
}
#endif

#endif /* BR_POLICY_H */
