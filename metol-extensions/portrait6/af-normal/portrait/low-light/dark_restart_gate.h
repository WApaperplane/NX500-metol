#ifndef NXL_DARK_RESTART_GATE_H
#define NXL_DARK_RESTART_GATE_H

#include <stdbool.h>
#include <stdint.h>

struct dark_restart_sample {
    uint32_t ms, frame, y_max, y_min, phase_result;
    int shutter;
    bool coherent, background, driving;
};

struct dark_restart_gate {
    struct dark_restart_sample last;
    unsigned stable_frames;
    bool missed_sample;
#if defined(NXL_AF_FOLLOW_SCAN) || defined(NXL_AF_NORMAL)
    bool motion_seen;
#endif
};

/* NX500 1.12 background JudgeOnly retry candidate. The OEM luminance knee
 * and noise hysteresis bound the flat, invalid-phase case. Routine phase
 * feedback, explicit focus, and in-flight commands remain with the OEM. */
static inline bool dark_restart_defer(struct dark_restart_gate *state,
                                     const struct dark_restart_sample *sample)
{
    /* The field AF counter normally advances every 67 ms in the capped
     * scene. A single read loss spanned up to 164 ms between fresh frames. */
    enum { MAX_FRESH_GAP_MS = 180 };
    uint32_t gap_ms = sample->ms - state->last.ms;
    if (sample->shutter == 0 && !sample->coherent && state->stable_frames &&
        gap_ms <= MAX_FRESH_GAP_MS && !state->missed_sample) {
        /* A torn read is ineligible itself. A following fresh, matching
         * sample can still use the existing history across one lost read. */
        state->missed_sample = true;
        return false;
    }
    state->missed_sample = false;
    if (!sample->coherent || !sample->background || sample->shutter != 0 ||
        sample->phase_result != 0 || sample->y_max >= 120 || sample->y_min >= 20) {
        state->stable_frames = 0;
#if defined(NXL_AF_FOLLOW_SCAN) || defined(NXL_AF_NORMAL)
        state->motion_seen = false;
#endif
        return false;
    }
    const struct dark_restart_sample *old = &state->last;
    if (gap_ms > MAX_FRESH_GAP_MS) state->stable_frames = 0;
    if (state->stable_frames && old->frame == sample->frame) {
#if defined(NXL_AF_FOLLOW_SCAN) || defined(NXL_AF_NORMAL)
        state->motion_seen |= sample->driving && !old->driving;
        if (!state->motion_seen) return false;
#endif
        return !sample->driving && state->stable_frames >= 3;
    }
    if (!state->stable_frames || sample->frame - old->frame > 3 ||
        sample->y_max > old->y_max + 39 || old->y_max > sample->y_max + 39 ||
        sample->y_min > old->y_min + 9 || old->y_min > sample->y_min + 9) {
        state->stable_frames = 1;
#if defined(NXL_AF_FOLLOW_SCAN) || defined(NXL_AF_NORMAL)
        state->motion_seen = false;
#endif
    } else {
#if defined(NXL_AF_FOLLOW_SCAN) || defined(NXL_AF_NORMAL)
        /* Only a quiet-to-driving edge inside this dark period counts. */
        state->motion_seen |= sample->driving && !old->driving;
#endif
        if (state->stable_frames < 3) ++state->stable_frames;
    }
    state->last = *sample;
#if defined(NXL_AF_FOLLOW_SCAN) || defined(NXL_AF_NORMAL)
    if (!state->motion_seen) return false;
#endif
    return !sample->driving && state->stable_frames >= 3;
}

#endif
