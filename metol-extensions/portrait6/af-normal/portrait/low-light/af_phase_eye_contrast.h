#ifndef NXL_AF_PHASE_EYE_CONTRAST_H
#define NXL_AF_PHASE_EYE_CONTRAST_H

#include "af_phase_hold.h"

enum {
    AF_EYE_CONTRAST_STABLE = 1, AF_EYE_CONTRAST_DROP = 2,
    AF_EYE_CONTRAST_PAIR_MS = 60, AF_EYE_CONTRAST_BASELINE_MS = 130,
};

struct af_eye_contrast_sample {
    uint32_t frame, view, tick, phase, position, mean, ratio, fine, repeat, y_max, y_min, area[6];
};

struct af_eye_contrast_history {
    struct af_eye_contrast_sample previous, baseline;
};

struct af_eye_contrast_advice {
    uint32_t generation, result, frame, position, first_tick, tick, baseline_tick, area[6];
};

struct af_phase_eye_contrast {
    struct af_eye_contrast_advice advice;
    uint32_t extended_since, extended, early_release;
};

static inline int eye_contrast_same(const struct af_eye_contrast_sample *a, const struct af_eye_contrast_sample *b)
{
    return a->frame && a->position == b->position && phase_hold_area(a->area, b->area) &&
        phase_hold_light(a->y_max, b->y_max, a->y_min, b->y_min) &&
        phase_hold_distance(a->mean, b->mean) <= a->mean / 10u + 256u;
}

/* Only comparable, repeated views can support a change to the base wait. */
static inline unsigned eye_contrast_ratio(const struct af_eye_contrast_sample *base, const struct af_eye_contrast_sample *p)
{
    if (!eye_contrast_same(base, p)) return 0;
    if (p->ratio * 4u <= base->ratio * 3u && p->fine * 4u <= base->fine * 3u) return AF_EYE_CONTRAST_DROP;
    if (phase_hold_distance(base->ratio, p->ratio) * 5u <= base->ratio &&
        phase_hold_distance(base->fine, p->fine) * 4u <= base->fine) return AF_EYE_CONTRAST_STABLE;
    return 0;
}

static inline struct af_eye_contrast_advice eye_contrast_observe(struct af_eye_contrast_history *history,
                                                               const struct af_eye_contrast_sample *p)
{
    struct af_eye_contrast_advice hint = {0};
    const struct af_eye_contrast_sample prior = history->previous;
    if (prior.frame && p->view == prior.view) return hint;
    history->previous = *p;
    const int pair = eye_contrast_same(&prior, p) && p->view - prior.view <= 3 &&
        p->tick - prior.tick <= AF_EYE_CONTRAST_PAIR_MS && p->repeat >= 850;
    if (p->phase == 2) {
        if (pair && prior.phase == 2 && p->ratio >= 160 && p->fine >= 32 &&
            eye_contrast_ratio(&prior, p) == AF_EYE_CONTRAST_STABLE)
            history->baseline = *p;
        return hint;
    }
    const struct af_eye_contrast_sample *base = &history->baseline;
    if (!pair || prior.phase > 1 || p->phase > 1 || p->tick - base->tick > AF_EYE_CONTRAST_BASELINE_MS + 150) return hint;
    const unsigned result = eye_contrast_ratio(base, &prior);
    if (!result || eye_contrast_ratio(base, p) != result) return hint;
    hint.result = result;
    hint.frame = p->frame;
    hint.position = p->position;
    hint.first_tick = prior.tick;
    hint.tick = p->tick;
    hint.baseline_tick = base->tick;
    for (unsigned i = 0; i < 6; ++i) hint.area[i] = p->area[i];
    return hint;
}

static inline unsigned eye_contrast_for_hold(const struct af_eye_contrast_advice *h,
                                            const volatile struct af_phase_hold *s,
                                            uint32_t now, uint32_t frame, uint32_t position)
{
    if (!h->result || h->result > AF_EYE_CONTRAST_DROP || !h->frame || h->position != position ||
        frame - h->frame > 4 || now - h->tick > AF_EYE_CONTRAST_PAIR_MS ||
        h->first_tick - s->since >= AF_PHASE_HOLD_MAX_MS || h->tick - h->first_tick > AF_EYE_CONTRAST_PAIR_MS ||
        h->tick - s->since >= AF_PHASE_HOLD_MAX_MS || s->since - h->baseline_tick > AF_EYE_CONTRAST_BASELINE_MS ||
        !phase_hold_area(h->area, s->anchor.area)) return 0;
    return h->result;
}

#endif
