#ifndef NXL_AF_PHASE_HOLD_H
#define NXL_AF_PHASE_HOLD_H

#include "af_phase_trace.h"

enum {
    AF_PHASE_HOLD_EYE = 1, AF_PHASE_HOLD_GROUP = 2,
#ifdef NXL_AF_PHASE_HOLD_CONTRAST
    AF_PHASE_HOLD_MS = 120, AF_PHASE_HOLD_MAX_MS = 150,
#else
    AF_PHASE_HOLD_MS = 100, AF_PHASE_HOLD_MAX_MS = 100,
#endif
    AF_PHASE_HOLD_FRESH_MS = 40, AF_PHASE_ANCHOR_GAP_MS = 55,
    AF_PHASE_HOLD_POSITION = 2, AF_PHASE_HOLD_TARGET = 58, AF_PHASE_HOLD_LIFE_MS = 80000,
};

struct af_phase_hold_anchor {
    uint32_t kind, frame, tick, position, cell, target, y_max, y_min, area[6];
};

struct af_phase_hold_counts {
    uint32_t armed[2], windows[2], callbacks[2], valid, expired, changed;
};

struct af_phase_hold {
    struct af_phase_hold_anchor anchor;
    uint32_t streak, kind, since, frame, tick, grade, target, used;
    struct af_phase_hold_counts counts;
};

static inline uint32_t phase_hold_distance(uint32_t a, uint32_t b)
{
    return a > b ? a - b : b - a;
}

static inline int phase_hold_light(uint32_t a, uint32_t b, uint32_t lo, uint32_t other)
{
    const uint32_t d = phase_hold_distance(a, b);
    return a >= 48 && a <= 65535 && b >= 48 && b <= 65535 &&
        (d <= 16 || d * 100u <= a * 18u) && phase_hold_distance(lo, other) <= 10;
}

static inline int phase_hold_area(const volatile uint32_t *a, const volatile uint32_t *b)
{
    for (unsigned i = 0; i < 6; ++i) if (a[i] != b[i]) return 0;
    return 1;
}

static inline unsigned phase_hold_region(const volatile uint32_t *a, unsigned faces)
{
    if (faces == 1 && a[4] == 528 && a[5] == 352 && a[2] >= 18 && a[2] <= 35 && a[3] >= 18 &&
        a[3] <= 35 && a[0] <= a[4] - a[2] && a[1] <= a[5] - a[3]) return AF_PHASE_HOLD_EYE;
    if (!faces && a[4] == 720 && a[5] == 480 && a[2] == 64 && a[3] == 64 &&
        a[0] == 136 && a[1] == 80) return AF_PHASE_HOLD_GROUP;
    return 0;
}

static inline void phase_hold_end(volatile struct af_phase_hold *s, volatile uint32_t *counter)
{
#ifdef NXL_AF_NORMAL
    (void)counter;
#else
    if (s->kind) ++*counter;
#endif
    s->kind = 0;
}

static inline void phase_hold_observe(volatile struct af_phase_hold *s, const volatile struct af_phase_publication *p)
{
    const unsigned kind = phase_hold_region(p->area, p->faces);
    const uint32_t cell = p->selected.cell;
    const uint32_t grade = p->selected.grade;
    const uint32_t target = p->selected.target;
    const int quiet = kind && p->stage == 2 && !((p->before_flags | p->flags) & 0x200u) &&
        p->position && p->position <= 65535 && p->position == p->before_position &&
        p->frame && p->frame == p->begin_frame && p->y_max >= 48 && p->y_max <= 65535 &&
        p->cell_count <= AF_PHASE_CELL_COUNT && cell < p->cell_count && target && target <= 65535 &&
        phase_hold_distance(target, p->position) <= AF_PHASE_HOLD_TARGET;
    volatile struct af_phase_hold_anchor *a = &s->anchor;
    const int same = quiet && a->kind == kind && phase_hold_area(a->area, p->area) &&
        phase_hold_distance(a->position, p->position) <= AF_PHASE_HOLD_POSITION &&
        phase_hold_light(a->y_max, p->y_max, a->y_min, p->y_min);
    const unsigned limit = s->kind == AF_PHASE_HOLD_EYE ? AF_PHASE_HOLD_MAX_MS : AF_PHASE_HOLD_MS;
    if (s->kind && p->tick - s->since >= limit) phase_hold_end(s, &s->counts.expired);
    if (grade == 2) {
        phase_hold_end(s, &s->counts.valid);
        if (!quiet || p->selected_raw_target != target ||
            ((p->cell_grades[cell / 4] >> ((cell % 4) * 8)) & 255u) != 2 ||
            (kind == AF_PHASE_HOLD_EYE && (p->reason != 5 || cell != 0))) {
            s->streak = 0;
            return;
        }
        if (a->frame == p->frame && s->streak) return;
        s->streak = same && s->streak && p->frame - a->frame <= 3 &&
            p->tick - a->tick <= AF_PHASE_ANCHOR_GAP_MS && phase_hold_distance(a->target, target) <= 20 ? 2u : 1u;
        a->kind = kind;
        a->frame = p->frame;
        a->tick = p->tick;
        a->position = p->position;
        a->cell = cell;
        a->target = target;
        a->y_max = p->y_max;
        a->y_min = p->y_min;
        for (unsigned i = 0; i < 6; ++i) a->area[i] = p->area[i];
        return;
    }

    const int from_eye = kind == AF_PHASE_HOLD_EYE && cell == 0 && p->reason == 5 && grade < 2 &&
        p->selected_raw_target == target && (p->cell_grades[0] & 255u) == grade;
    const int from_group = kind == AF_PHASE_HOLD_GROUP && grade == 0 && p->reason == 1 &&
        p->source.kind == AF_PHASE_SELECTOR_REJECT && p->source.marks == 1 &&
        p->source.cell == cell && p->source.grade == grade && p->source.target == target;
    if (!same || a->cell != cell || !(from_eye || from_group)) {
        phase_hold_end(s, &s->counts.changed);
    } else if (!s->kind && s->streak >= 2 && p->before.grade == 2 && p->before.cell == cell &&
               p->frame - a->frame > 0 && p->frame - a->frame <= 3 &&
               p->tick - a->tick <= AF_PHASE_ANCHOR_GAP_MS) {
        s->kind = kind;
        s->since = p->tick;
        s->used = 0;
#ifndef NXL_AF_NORMAL
        ++s->counts.armed[kind - 1];
#endif
    }
    s->streak = 0; /* A later weak frame never refreshes this deadline. */
    if (!s->kind) return;
    s->frame = p->frame;
    s->tick = p->tick;
    s->grade = grade;
    s->target = target;
}

#endif
