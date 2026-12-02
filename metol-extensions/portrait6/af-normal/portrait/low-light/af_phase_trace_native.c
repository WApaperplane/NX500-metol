/* Record the original selector's result and its origin in temporary RAM. */
#include "af_trial.h"

enum {
    PHASE_GAF = 0x81550408u,
    PHASE_RING = 0x816d4410u,
    PHASE_RING_TYPE = 0x80625da8u,
    PHASE_CLOCK = 0x804dd064u,
    PHASE_LENS_GUARD = 0x816d41ecu,
    PHASE_LENS_TYPE = 0x80624ed0u,
    PHASE_MAX_STACK_GAP = 2048u,
};

__attribute__((section(".af_trial_data_link"), used, visibility("hidden")))
volatile uint32_t nxl_af_trial_data;

static inline uint32_t word(uint32_t at) { return *(const volatile uint32_t *)(uintptr_t)at; }
static inline uint32_t half(uint32_t at) { return *(const volatile uint16_t *)(uintptr_t)at; }
static inline uint32_t byte(uint32_t at) { return *(const volatile uint8_t *)(uintptr_t)at; }
static inline void barrier(void) { __asm__ volatile("dmb sy" ::: "memory"); }

static volatile struct af_trial_shared *active_trial(void)
{
    const uint32_t data = nxl_af_trial_data;
    if (!af_trial_data_address(data) || word(PHASE_RING) != PHASE_RING_TYPE) return 0;
    volatile struct af_trial_shared *lease = (volatile struct af_trial_shared *)(uintptr_t)data;
    return lease->marker == AF_TRIAL_MARK && !lease->retired ? lease : 0;
}

static uint32_t lens_position(void)
{
    if (!(word(PHASE_LENS_GUARD) & 1u) || word(PHASE_LENS_GUARD + 4u) != PHASE_LENS_TYPE) return UINT32_MAX;
    return word(PHASE_LENS_GUARD + 12u);
}

#ifdef NXL_AF_NORMAL
static inline int normal_live(const volatile struct af_normal *normal, uint32_t now)
{
    return normal->enabled && now - normal->heartbeat <= AF_NORMAL_PERMIT_MS;
}

static void normal_observe(volatile struct af_trial_shared *lease, const volatile struct af_phase_publication *row)
{
    volatile struct af_normal *normal = &lease->normal;
    if (normal->frame != row->frame) {
        normal->frame = 0;
        barrier();
        normal->tick = row->tick;
        barrier();
        normal->frame = row->frame;
    }
    if (normal_live(normal, row->tick)) phase_hold_observe(&lease->phase_hold, row);
    else lease->phase_hold.streak = lease->phase_hold.kind = 0;
}

__attribute__((noinline, used)) unsigned nxl_cover_hold(uint32_t algorithm, unsigned direction, unsigned scan)
{
    if (direction || !algorithm || word(algorithm) != 0x80625078u || word(algorithm + 4u) != PHASE_RING ||
        (scan && word(algorithm + 0x38u) != 1)) return 0;
    volatile struct af_trial_shared *lease = active_trial();
    if (!lease) return 0;
    const volatile struct af_normal *normal = &lease->normal;
    const uint32_t now = ((uint32_t (*)(void))(uintptr_t)PHASE_CLOCK)();
    const uint32_t frame = word(PHASE_RING + 8u), pos = lens_position();
    const uint32_t y_max = word(PHASE_GAF + 0x2a08u), y_min = word(PHASE_GAF + 0x2a0cu);
    const uint32_t sampled = normal->cover_frame;
    barrier();
    if (!normal_live(normal, now) || !sampled || frame - sampled > 1 ||
        now - normal->cover_tick > AF_NORMAL_SAMPLE_MS || normal->cover_position != pos ||
        byte(PHASE_GAF + 0x5cu) != 2 || (word(PHASE_GAF + 4u) & 0x204u) ||
        word(PHASE_GAF + 0xac8u) || word(PHASE_GAF + 0xaacu) || y_max >= 120 || y_min >= 20 ||
        phase_hold_distance(y_max, normal->cover_y_max) > 39 ||
        phase_hold_distance(y_min, normal->cover_y_min) > 9) return 0;
    uint32_t control = word(algorithm + 8u);
    uint32_t (*get)(uint32_t, uint32_t) = (uint32_t (*)(uint32_t, uint32_t))(uintptr_t)0x80332948u;
    if (!control || get(control, 0x40001u) != 1 || get(control, 0x40005u)) return 0;
    const unsigned region = get(control, 0x4001cu);
    barrier();
    return (!region || region == 3) && !lease->retired && normal_live(normal, now) && sampled == normal->cover_frame &&
        frame == word(PHASE_RING + 8u) && pos == lens_position() && !(word(PHASE_GAF + 4u) & 0x204u);
}
#endif

static inline void read_choice(volatile struct af_phase_choice *choice, uint32_t address)
{
    choice->cell = word(address);
    choice->grade = word(address + 4u);
    choice->target = word(address + 8u);
}

__attribute__((noinline, used)) void nxl_phase_begin(uint32_t stack, uint32_t update)
{
    volatile struct af_trial_shared *lease = active_trial();
    if (!lease) return;
    volatile struct af_phase_trace_state *state = &lease->phase_trace;
#ifndef NXL_AF_NORMAL
    if (state->owner_stack) ++state->unmatched;
#endif
    state->owner_stack = 0;
    const uint32_t frame = word(PHASE_RING + 8u);
    if (!frame) return;
#ifndef NXL_AF_NORMAL
    const uint32_t now = ((uint32_t (*)(void))(uintptr_t)PHASE_CLOCK)();
    if (now - lease->started_ms >= AF_TRIAL_LIFE_MS) return;
#endif
    state->begin_frame = frame;
    state->update = update;
    state->before_position = lens_position();
    state->before_flags = word(PHASE_GAF + 4u);
    read_choice(&state->before, PHASE_GAF + 0xaa8u);
    state->source.kind = state->source.marks = 0;
    state->source.cell = state->source.grade = state->source.target = UINT32_MAX;
    state->owner_stack = stack;
}

__attribute__((noinline, used)) void nxl_phase_source(uint32_t kind, uint32_t cell, uint32_t grade,
                                                       uint32_t target, uint32_t stack)
{
    volatile struct af_trial_shared *lease = active_trial();
    if (!lease) return;
    volatile struct af_phase_trace_state *state = &lease->phase_trace;
    const uint32_t owner = state->owner_stack;
    if (!owner || stack > owner || owner - stack > PHASE_MAX_STACK_GAP ||
        state->begin_frame != word(PHASE_RING + 8u)) return;
    volatile struct af_phase_source *source = &state->source;
    source->kind = kind;
    source->cell = cell;
    source->grade = grade;
    source->target = target;
    ++source->marks;
}

__attribute__((noinline, used)) void nxl_phase_publish(uint32_t stack)
{
    volatile struct af_trial_shared *lease = active_trial();
    if (!lease) return;
    volatile struct af_phase_trace_state *state = &lease->phase_trace;
    if (state->owner_stack != stack) {
#ifndef NXL_AF_NORMAL
        ++state->unmatched;
#endif
        return;
    }
    state->owner_stack = 0;
    const uint32_t now = ((uint32_t (*)(void))(uintptr_t)PHASE_CLOCK)();
    const uint32_t frame = word(PHASE_RING + 8u);
    if (!frame) return;
#ifdef NXL_AF_NORMAL
    volatile struct af_phase_publication *row = &state->current;
#else
    if (now - lease->started_ms >= AF_TRIAL_LIFE_MS) return;
    const uint32_t sequence = state->written + 1u;
    volatile struct af_phase_publication *row = &state->ring[(sequence - 1u) & (AF_PHASE_TRACE_SLOTS - 1u)];
    row->sequence = 0;
    barrier();
#endif
    row->frame = frame;
    row->tick = now;
    row->begin_frame = state->begin_frame;
#ifndef NXL_AF_NORMAL
    row->update = state->update;
    row->request_tick = word(PHASE_GAF + 0xccu);
#endif
    row->before.cell = state->before.cell;
    row->before.grade = state->before.grade;
    row->before.target = state->before.target;
    row->before_position = state->before_position;
    row->before_flags = state->before_flags;
    read_choice(&row->selected, PHASE_GAF + 0xaa8u);
#ifndef NXL_AF_NORMAL
    read_choice(&row->saved, PHASE_GAF + 0xab4u);
#endif
    row->source.kind = state->source.kind;
    row->source.cell = state->source.cell;
    row->source.grade = state->source.grade;
    row->source.target = state->source.target;
    row->source.marks = state->source.marks;
    row->position = lens_position();
    row->flags = word(PHASE_GAF + 4u);
    row->stage = byte(PHASE_GAF + 0x5cu);
    row->faces = word(PHASE_GAF + 0xac8u);
    row->reason = byte(PHASE_GAF + 0x21u);
    const uint32_t count = word(PHASE_GAF + 0x2cu);
    row->cell_count = count;
    row->y_max = word(PHASE_GAF + 0x2a08u);
    row->y_min = word(PHASE_GAF + 0x2a0cu);
    for (unsigned i = 0; i < 6u; ++i) row->area[i] = word(PHASE_GAF + 0x29f0u + 4u * i);
#ifdef NXL_AF_NORMAL
    if (row->selected.cell < AF_PHASE_CELL_COUNT) {
        const unsigned i = row->selected.cell / 4u;
        row->cell_grades[i] = word(PHASE_GAF + 0x598u + 4u * i);
    }
#else
    for (unsigned i = 0; i < sizeof row->cell_grades / sizeof row->cell_grades[0]; ++i) {
        /* The table is word-aligned. Its last word includes one reserved byte,
         * which the reader skips. */
        row->cell_grades[i] = word(PHASE_GAF + 0x598u + 4u * i);
    }
#endif
    row->selected_raw_target = row->selected.cell < AF_PHASE_CELL_COUNT ?
        half(PHASE_GAF + 0x552u + 2u * row->selected.cell) : UINT32_MAX;
#ifdef NXL_AF_NORMAL
    normal_observe(lease, row);
#else
    row->saved_raw_target = row->saved.cell < AF_PHASE_CELL_COUNT ?
        half(PHASE_GAF + 0x552u + 2u * row->saved.cell) : UINT32_MAX;
#ifdef NXL_AF_PHASE_HOLD
    if (now - lease->started_ms < AF_PHASE_HOLD_LIFE_MS) phase_hold_observe(&lease->phase_hold, row);
#endif
    barrier();
    if (lease->retired) return;
    row->sequence = sequence;
    barrier();
    state->written = sequence;
#endif
}

#ifdef NXL_AF_PHASE_HOLD
#ifdef NXL_AF_PHASE_HOLD_CONTRAST
static unsigned phase_eye_signal(volatile struct af_trial_shared *lease, uint32_t now, uint32_t frame, uint32_t position)
{
    const volatile uint32_t *raw = (const volatile uint32_t *)&lease->phase_eye_contrast.advice;
    struct af_eye_contrast_advice hint;
    uint32_t *copy = (uint32_t *)&hint;
    const uint32_t generation = raw[0];
    if (!generation || generation & 1u) return 0;
    barrier();
    for (unsigned i = 0; i < sizeof hint / 4u; ++i) copy[i] = raw[i];
    barrier();
    if (copy[0] != generation || raw[0] != generation) return 0;
    return eye_contrast_for_hold(&hint, &lease->phase_hold, now, frame, position);
}
#endif

__attribute__((noinline, used)) unsigned nxl_phase_hold(uint32_t algorithm)
{
    volatile struct af_trial_shared *lease = active_trial();
    if (!lease || !lease->phase_hold.kind) return 0;
    volatile struct af_phase_hold *s = &lease->phase_hold;
    const uint32_t now = ((uint32_t (*)(void))(uintptr_t)PHASE_CLOCK)();
    const uint32_t age = now - s->since;
    const unsigned limit = s->kind == AF_PHASE_HOLD_EYE ? AF_PHASE_HOLD_MAX_MS : AF_PHASE_HOLD_MS;
    if (age >= limit
#ifdef NXL_AF_NORMAL
        || !normal_live(&lease->normal, now)
#else
        || now - lease->started_ms >= AF_PHASE_HOLD_LIFE_MS
#endif
    ) {
        phase_hold_end(s, &s->counts.expired);
        return 0;
    }
    const uint32_t grade = word(PHASE_GAF + 0xaacu), frame = word(PHASE_RING + 8u);
    if (grade == 2) {
        phase_hold_end(s, &s->counts.valid);
        return 0;
    }
    const uint32_t flags = word(PHASE_GAF + 4u);
    const uint32_t cell = word(PHASE_GAF + 0xaa8u);
    const uint32_t reason = byte(PHASE_GAF + 0x21u);
    const uint32_t pos = lens_position();
    const unsigned kind = s->kind;
    if (!algorithm || word(algorithm) != 0x80625078u || word(algorithm + 4u) != PHASE_RING ||
        word(algorithm + 0x38u) != 1 || byte(PHASE_GAF + 0x5cu) != 2 ||
        (flags & 0x200u) || !!(flags & 4u) != (kind == AF_PHASE_HOLD_EYE) ||
        word(PHASE_GAF + 0xac8u) != (kind == AF_PHASE_HOLD_EYE ? 1u : 0u) ||
        frame - s->frame > 1 || now - s->tick > AF_PHASE_HOLD_FRESH_MS ||
        grade != s->grade || cell != s->anchor.cell || word(PHASE_GAF + 0xab0u) != s->target ||
        (kind == AF_PHASE_HOLD_EYE && (reason != 5 || byte(PHASE_GAF + 0x598u) != grade)) ||
        (kind == AF_PHASE_HOLD_GROUP && reason != 1) ||
        phase_hold_distance(pos, s->anchor.position) > AF_PHASE_HOLD_POSITION ||
        !phase_hold_area(s->anchor.area, (const volatile uint32_t *)(uintptr_t)(PHASE_GAF + 0x29f0u)) ||
        !phase_hold_light(s->anchor.y_max, word(PHASE_GAF + 0x2a08u), s->anchor.y_min, word(PHASE_GAF + 0x2a0cu))) {
        phase_hold_end(s, &s->counts.changed);
        return 0;
    }
    uint32_t control = word(algorithm + 8u);
    uint32_t (*get)(uint32_t, uint32_t) = (uint32_t (*)(uint32_t, uint32_t))(uintptr_t)0x80332948u;
    if (!control || get(control, 0x40001u) != 1 || get(control, 0x40005u) ||
        get(control, 0x40015u) || get(control, 0x40016u) || get(control, 0x40014u) != 1 ||
        lease->retired || frame != word(PHASE_RING + 8u) || pos != lens_position() ||
        grade != word(PHASE_GAF + 0xaacu) || flags != word(PHASE_GAF + 4u)) {
        phase_hold_end(s, &s->counts.changed);
        return 0;
    }
#ifdef NXL_AF_PHASE_HOLD_CONTRAST
    if (kind == AF_PHASE_HOLD_EYE) {
        volatile struct af_phase_eye_contrast *eye = &lease->phase_eye_contrast;
        const unsigned signal = phase_eye_signal(lease, now, frame, pos);
        if (signal == AF_EYE_CONTRAST_DROP) {
            phase_hold_end(s, &eye->early_release);
            return 0;
        }
        if (age >= AF_PHASE_HOLD_MS) {
            if (signal != AF_EYE_CONTRAST_STABLE) {
                phase_hold_end(s, &s->counts.expired);
                return 0;
            }
#ifndef NXL_AF_NORMAL
            if (eye->extended_since != s->since) {
                eye->extended_since = s->since;
                ++eye->extended;
            }
#endif
        }
    }
#endif
#ifndef NXL_AF_NORMAL
    if (!s->used) ++s->counts.windows[kind - 1];
    s->used = 1;
    ++s->counts.callbacks[kind - 1];
#endif
    return 1;
}
#endif

#define SAVE_NATIVE \
    "push {r0-r3, r12, lr}\n" \
    "mrs r12, cpsr\n" \
    "push {r3, r12}\n"
#define RESTORE_NATIVE \
    "pop {r3, r12}\n" \
    "msr cpsr_f, r12\n" \
    "pop {r0-r3, r12, lr}\n"
#define SOURCE_CALL \
    "sub sp, sp, #8\n" \
    "add r12, sp, #40\n" \
    "str r12, [sp]\n" \
    "bl nxl_phase_source\n" \
    "add sp, sp, #8\n"
#define TRACE_STUB(name, body) \
    ".pushsection .text.nxl_phase_trace_" #name ",\"ax\",%progbits\n" \
    ".arm\n.align 2\n.global nxl_phase_trace_" #name "\n" \
    ".type nxl_phase_trace_" #name ",%function\nnxl_phase_trace_" #name ":\n" \
    body ".ltorg\n.popsection\n"

#ifdef NXL_AF_NORMAL
#define COVER_STUB(name, resume) \
    TRACE_STUB(name, SAVE_NATIVE \
        "mov r0, r5\nmov r1, #0\nmov r2, #1\nbl nxl_cover_hold\ncmp r0, #0\nbne 1f\n" \
        RESTORE_NATIVE resume \
        "1:\n" RESTORE_NATIVE "ldr pc, =0x80348e84\n")
#endif

__asm__(
    TRACE_STUB(begin,
        SAVE_NATIVE
        "ldr r1, [r0, #0xec]\nadd r0, sp, #32\nbl nxl_phase_begin\n"
        RESTORE_NATIVE
        "mov r5, r0\nmov r7, r1\nldr pc, =0x80351880\n")
    TRACE_STUB(cell,
        "ldrb r1, [r1, #0x598]\nldrh r0, [r0, #2]\n"
        SAVE_NATIVE
        "mov r3, r0\nmov r12, r1\nmov r1, r2\nmov r2, r12\nmov r0, #1\n"
        SOURCE_CALL
        RESTORE_NATIVE
        "ldr pc, =0x8034e890\n")
    TRACE_STUB(reject,
        "str r1, [r4, #0xaac]\nstr r3, [r4, #0xaa8]\n"
        SAVE_NATIVE
        "mov r12, r3\nmov r3, r2\nmov r2, r1\nmov r1, r12\nmov r0, #2\n"
        SOURCE_CALL
        RESTORE_NATIVE
        "ldr pc, =0x8034f5d4\n")
    TRACE_STUB(publish,
        SAVE_NATIVE
        "add r0, sp, #32\nbl nxl_phase_publish\n"
        RESTORE_NATIVE
        "mov r0, #1\nadd sp, sp, #0x34\nldr pc, =0x8035194c\n")
#ifdef NXL_AF_PHASE_HOLD
    TRACE_STUB(hold,
        SAVE_NATIVE
        "mov r0, r5\nbl nxl_phase_hold\ncmp r0, #0\nbne 1f\n"
        RESTORE_NATIVE
        "mov r0, r5\nldr lr, =0x80349c9c\nldr pc, =0x80348c68\n"
        "1:\n"
        RESTORE_NATIVE
        "ldr pc, =0x80349c9c\n")
#endif
#ifdef NXL_AF_NORMAL
    COVER_STUB(near, "mov r0, r5\nldr lr, =0x80348fdc\nldr pc, =0x80341e64\n")
    COVER_STUB(inf, "mov r0, r5\nldr lr, =0x80348e1c\nldr pc, =0x8033f8e8\n")
    COVER_STUB(iir, "ldr r4, [r7, #0xc80]\nldr r1, =0x8074e190\nldr pc, =0x80349090\n")
    COVER_STUB(limit, "mov r1, #0x12\nmovt r1, #4\nldr pc, =0x80349164\n")
    TRACE_STUB(judge,
        "ldr r1, =0x8074d3d0\nmov r2, r6\nmov r3, r5\nldr r12, =0x8034cbd0\nblx r12\n"
        "ldr r0, [r4, #8]\nmovw r1, #3\nmovt r1, #4\nldr r12, =0x80332948\nblx r12\n"
        "ldr lr, =0x8034387c\ncmp r0, #1\nldrne pc, =0x80343884\n"
        "push {r0-r3, r12, lr}\nmov r0, r4\nmov r1, r6\nmov r2, #0\nbl nxl_cover_hold\n"
        "cmp r0, #0\npop {r0-r3, r12, lr}\nmovne r0, #0\nldrne pc, =0x80343884\nldr pc, =0x80343c5c\n")
#endif
);
