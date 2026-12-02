#ifndef NXL_AF_PHASE_TRACE_H
#define NXL_AF_PHASE_TRACE_H

#include <stdint.h>

enum {
    AF_PHASE_CELL_COUNT = 35u,
    AF_PHASE_TRACE_SLOTS = 8u,
    AF_PHASE_INDIRECT = 0xe51ff004u,
    AF_PHASE_FROM_CELL = 1u,
    AF_PHASE_SELECTOR_REJECT = 2u,
};

/* updateAFPhaseResultMain entry/exit, the saved-cell reload, and the
 * selector's explicit no-candidate store, in NX500 1.12. */
#ifdef NXL_AF_PHASE_HOLD
#define AF_PHASE_HOLD_BRANCH(X) X(hold, 0x80349c94u, 0xe1a00005u, 0xebfffbf2u, 0x200u)
#else
#define AF_PHASE_HOLD_BRANCH(X)
#endif

#ifndef NXL_AF_NORMAL
#define AF_PHASE_TRACE_BRANCHES(X) \
    X(begin,   0x80351878u, 0xe1a05000u, 0xe1a07001u, 0x000u) \
    X(cell,    0x8034e888u, 0xe5d11598u, 0xe1d000b2u, 0x080u) \
    X(reject,  0x8034f5ccu, 0xe5841aacu, 0xe5843aa8u, 0x100u) \
    X(publish, 0x80351944u, 0xe3a00001u, 0xe28dd034u, 0x180u) \
    AF_PHASE_HOLD_BRANCH(X)
#else
#define AF_PHASE_TRACE_BRANCHES(X) \
    X(begin,   0x80351878u, 0xe1a05000u, 0xe1a07001u, 0x000u) \
    X(cell,    0x8034e888u, 0xe5d11598u, 0xe1d000b2u, 0x034u) \
    X(reject,  0x8034f5ccu, 0xe5841aacu, 0xe5843aa8u, 0x084u) \
    X(publish, 0x80351944u, 0xe3a00001u, 0xe28dd034u, 0x0d4u) \
    X(hold,    0x80349c94u, 0xe1a00005u, 0xebfffbf2u, 0x104u) \
    X(near,    0x80348fd4u, 0xe1a00005u, 0xebffe3a1u, 0x150u) \
    X(inf,     0x80348e14u, 0xe1a00005u, 0xebffdab2u, 0x1a8u) \
    X(iir,     0x80349088u, 0xe5974c80u, 0xe59f1184u, 0x200u) \
    X(limit,   0x8034915cu, 0xe3a01012u, 0xe3401004u, 0x258u)
#define AF_COVER_JUDGE_OFFSET 0x2acu
#endif

#define AF_PHASE_TRACE_PIN(name, site, word0, word1, offset) {site + 4u, word1}, {site, word0},
static const uint32_t af_phase_trace_words[][2] = {
    AF_PHASE_TRACE_BRANCHES(AF_PHASE_TRACE_PIN)
#ifdef NXL_AF_NORMAL
    {0x80343d3cu, 0x8074d3d0u}, {0x8034385cu, 0xe59f14d8u},
#endif
};
#undef AF_PHASE_TRACE_PIN

struct af_phase_source {
    uint32_t kind, cell, grade, target, marks;
};

struct af_phase_choice {
    uint32_t cell, grade, target;
};

struct af_phase_publication {
    uint32_t sequence, frame, tick, begin_frame, update, request_tick;
    struct af_phase_choice before, selected, saved;
    struct af_phase_source source;
    uint32_t before_position, before_flags, position, flags, stage, faces, reason, cell_count, y_max, y_min;
    uint32_t area[6];
    uint32_t cell_grades[(AF_PHASE_CELL_COUNT + 3) / 4];
    uint32_t selected_raw_target, saved_raw_target;
};

struct af_phase_trace_state {
    uint32_t owner_stack, begin_frame, update, before_position, before_flags;
    struct af_phase_choice before;
    struct af_phase_source source;
#ifdef NXL_AF_NORMAL
    struct af_phase_publication current;
#else
    uint32_t written, unmatched;
    struct af_phase_publication ring[AF_PHASE_TRACE_SLOTS];
#endif
};

/* The two labels require an exact, matched native marker. An apparent raw
 * match alone cannot distinguish an explicit selector rejection. */
static inline unsigned af_phase_trace_route(const struct af_phase_publication *row)
{
    if (row->source.marks != 1 || row->frame != row->begin_frame ||
        row->source.cell != row->selected.cell || row->source.grade != row->selected.grade ||
        row->source.target != row->selected.target || !row->cell_count ||
        row->cell_count > AF_PHASE_CELL_COUNT || row->selected.cell >= row->cell_count ||
        row->selected.grade >= 2) return 0;
    if (row->source.kind == AF_PHASE_SELECTOR_REJECT)
        return row->selected.grade == 0 && row->reason == 1 ? AF_PHASE_SELECTOR_REJECT : 0;
    if (row->source.kind == AF_PHASE_FROM_CELL && row->before.cell == row->selected.cell &&
        row->before.grade == 2 && row->selected_raw_target == row->selected.target) {
        const uint32_t cell = row->selected.cell;
        if (((row->cell_grades[cell / 4] >> ((cell % 4) * 8)) & 255u) == row->selected.grade)
            return AF_PHASE_FROM_CELL;
    }
    return 0;
}

#endif
