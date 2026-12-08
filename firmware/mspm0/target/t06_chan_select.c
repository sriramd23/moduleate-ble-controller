/*
 * t06_chan_select.c - see t06_chan_select.h.  Pure admission logic only.
 */
#include "t06_chan_select.h"

bool t06_chan_selector_valid(uint32_t selector, ads1115_channel_t *ch)
{
    switch (selector) {
    case 0u: if (ch != NULL) { *ch = ADS1115_CH_AIN0; } return true;
    case 1u: if (ch != NULL) { *ch = ADS1115_CH_AIN1; } return true;
    case 2u: if (ch != NULL) { *ch = ADS1115_CH_AIN2; } return true;
    case 3u: if (ch != NULL) { *ch = ADS1115_CH_AIN3; } return true;
    default: return false;
    }
}

bool t06_chan_admit(uint32_t gate, uint32_t discard, bool clock_supported,
                    uint32_t selector, t06_diag_cfg_t *cfg,
                    t06_chan_admission_t *res)
{
    t06_chan_admission_t r;
    ads1115_channel_t ch = ADS1115_CH_AIN0;
    t06_diag_cfg_t proposed;

    r.selector_snapshot = selector;
    r.selected_channel = T06_CHAN_SELECTOR_INVALID;
    r.refusal_mask = 0u;

    if (gate != T06_CHAN_GATE_MAGIC) {
        r.refusal_mask |= T06_CHAN_REFUSE_GATE;
    }
    if (discard != 0u) {
        r.refusal_mask |= T06_CHAN_REFUSE_DISCARD;
    }
    if (!clock_supported) {
        r.refusal_mask |= T06_CHAN_REFUSE_CLOCK;
    }
    if (t06_chan_selector_valid(selector, &ch)) {
        r.selected_channel = (uint32_t)ch;
    } else {
        r.refusal_mask |= T06_CHAN_REFUSE_CHANNEL;
    }
    t06_diag_proposed_config(&proposed);
    if (cfg == NULL || proposed.budget_us == 0u) {
        r.refusal_mask |= T06_CHAN_REFUSE_CONFIG;
    }

    if (r.refusal_mask == 0u) {
        proposed.config.channel = ch;
        proposed.hw_config_reviewed = true; /* runtime gate was deliberate */
        *cfg = proposed;
    }
    if (res != NULL) {
        *res = r;
    }
    return r.refusal_mask == 0u;
}
