#ifndef NXL_DARK_FOCUS_GATE_H
#define NXL_DARK_FOCUS_GATE_H

#include <stdbool.h>
#include <stdint.h>
#include "af_trial.h"

struct focus_region {
    uint32_t x, y, w, h, source_w, source_h;
};

struct focus_sample {
    uint32_t ms, frame, phase, target, position, stage, y_max, y_min;
    struct focus_region region;
    int shutter;
    unsigned faces;
    bool coherent, driving, face_valid, face_mode;
};

struct focus_hold {
    uint32_t action, valid_until;
};

struct focus_gate {
    struct focus_sample prior, anchor;
    uint32_t pressed_at;
    unsigned near_frames, direction_frames;
    bool have_prior, have_press, have_anchor;
};

enum {
    FOCUS_SAMPLE_GAP = 170, FOCUS_SETTLE_MS = 125, FOCUS_RETURN_MS = 180, FOCUS_TRACK_MS = 245,
    FOCUS_LENS_QUIET = 12, FOCUS_DEPTH_CHANGE = 24, FOCUS_TARGET_AGREES = 18,
};

static inline uint32_t focus_delta(uint32_t a, uint32_t b)
{
    return a > b ? a - b : b - a;
}

static inline bool focus_person_region(const struct focus_sample *s)
{
    const struct focus_region *r = &s->region;
    return s->face_valid && s->faces == 1 && r->source_w == 528 && r->source_h == 352 &&
        r->w >= 7 && r->h >= 7 && r->w <= 160 && r->h <= 160 &&
        r->x <= 528 - r->w && r->y <= 352 - r->h;
}

static inline bool focus_eye_region(const struct focus_sample *s)
{
    return focus_person_region(s) && s->region.w <= 32 && s->region.h <= 32;
}

static inline bool focus_area_related(const struct focus_region *eye, const struct focus_region *now, bool narrow)
{
    uint32_t ex = 2 * eye->x + eye->w, ey = 2 * eye->y + eye->h;
    if (!narrow)
        return ex >= 2 * now->x && ex < 2 * (now->x + now->w) &&
            ey >= 2 * now->y && ey < 2 * (now->y + now->h);
    return focus_delta(ex, 2 * now->x + now->w) <= eye->w &&
        focus_delta(ey, 2 * now->y + now->h) <= eye->h &&
        focus_delta(now->w, eye->w) <= eye->w / 2 && focus_delta(now->h, eye->h) <= eye->h / 2;
}

static inline bool focus_phase_target(const struct focus_sample *s)
{
    return s->phase == 2 && s->target > 0 && s->target <= 65535;
}

static inline struct focus_hold dark_focus_decision(struct focus_gate *g, const struct focus_sample *s)
{
    const struct focus_hold stock = {0};
    if (!s->coherent || s->shutter < 0 || !s->face_mode || !s->frame ||
        s->stage != (s->shutter ? 3u : 2u) || s->y_max >= AF_FOCUS_Y_MAX ||
        s->y_min >= AF_FOCUS_Y_MIN || !s->position || s->position > 65535 ||
        s->faces > 1 || s->phase > 2) {
        /* Preserve a clean press edge even if the AF task has not changed stage yet. */
        bool early_edge = s->coherent && s->shutter == 1 && s->stage == 2 && s->face_mode &&
            ((g->have_press && s->ms - g->pressed_at < FOCUS_SETTLE_MS) ||
             (g->have_prior && g->prior.shutter == 0));
        if (early_edge && s->y_max < AF_FOCUS_Y_MAX && s->y_min < AF_FOCUS_Y_MIN && !s->driving) {
            if (!g->have_press) g->pressed_at = s->ms;
            g->have_press = true;
            return stock;
        }
        *g = (struct focus_gate){0};
        return stock;
    }

    if (g->have_prior && s->ms - g->prior.ms > FOCUS_SAMPLE_GAP) *g = (struct focus_gate){0};
    bool fresh = !g->have_prior || s->frame != g->prior.frame;
    if (s->shutter == 1 && !g->have_press && g->have_prior && g->prior.shutter == 0) {
        g->have_press = true;
        g->pressed_at = s->ms;
    }
    if (!s->shutter) g->have_press = false;
    if (s->driving) {
        g->have_press = false;
        g->have_anchor = false;
        g->near_frames = g->direction_frames = 0;
    }

    bool eye = focus_eye_region(s), person = focus_person_region(s);
    bool target = focus_phase_target(s);
    bool near = target && focus_delta(s->target, s->position) <= FOCUS_LENS_QUIET;
    bool candidate_far = target && focus_delta(s->target, s->position) >= FOCUS_DEPTH_CHANGE;
    bool previous_far = g->have_prior && focus_phase_target(&g->prior) &&
        focus_delta(g->prior.target, g->prior.position) >= FOCUS_DEPTH_CHANGE;
    if (fresh) {
        bool stable = g->have_prior && focus_eye_region(&g->prior) && eye &&
            focus_area_related(&g->prior.region, &s->region, true) &&
            focus_delta(s->position, g->prior.position) <= FOCUS_LENS_QUIET;
        if (eye && near && !s->driving) {
            g->near_frames = stable && g->near_frames ? 2u : 1u;
            if (g->near_frames == 2) { g->anchor = *s; g->have_anchor = true; }
        } else {
            g->near_frames = 0;
        }
        bool same_direction = candidate_far && previous_far &&
            (s->target > s->position) == (g->prior.target > g->prior.position) &&
            focus_delta(s->target, g->prior.target) <= FOCUS_TARGET_AGREES;
        g->direction_frames = candidate_far ? (same_direction ? 2u : 1u) : 0;
    }

    if (g->direction_frames >= 2 || (g->have_anchor &&
        (focus_delta(s->position, g->anchor.position) > FOCUS_LENS_QUIET ||
         focus_delta(s->y_max, g->anchor.y_max) > 39 || focus_delta(s->y_min, g->anchor.y_min) > 9 ||
         (person && !focus_area_related(&g->anchor.region, &s->region, eye)))))
        g->have_anchor = false;

    struct focus_hold hold = {0};
    bool settling = s->shutter && g->have_press && s->ms - g->pressed_at < FOCUS_SETTLE_MS;
    bool jumping = target && g->have_prior && focus_phase_target(&g->prior) &&
        focus_person_region(&g->prior) && focus_area_related(&g->prior.region, &s->region, true) &&
        focus_delta(s->target, g->prior.target) > FOCUS_DEPTH_CHANGE && g->direction_frames < 2;
    if (!s->driving && person && settling && (!target || jumping)) {
        /* Wait for the current portrait AF area to yield phase. Release the
         * stock contrast fallback on schedule, even if phase stays unavailable. */
        hold = (struct focus_hold){AF_HOLD_FIRST_PRESS, g->pressed_at + FOCUS_SETTLE_MS};
    } else if (!s->driving && !settling && g->have_anchor &&
               (person || (!s->face_valid && !s->faces && (!target || near)))) {
        unsigned max_gap = eye ? FOCUS_TRACK_MS : FOCUS_RETURN_MS;
        if (s->ms - g->anchor.ms < max_gap)
            hold = (struct focus_hold){eye ? AF_HOLD_TRACK : AF_HOLD_RECOVERY, g->anchor.ms + max_gap};
    }
    if (settling && target && !jumping) g->have_press = false;
    /* Never renew the underlying anchor from duplicate reads of one frame. */
    if (fresh) g->prior = *s;
    g->have_prior = true;
    return hold;
}

#endif
