#ifndef NXL_AF_TRIAL_H
#define NXL_AF_TRIAL_H

#include <stdint.h>
#ifdef NXL_AF_LOCAL_STEP
#include "af_local_step.h"
#endif
#ifdef NXL_AF_PHASE_TRACE
#include "af_phase_trace.h"
#endif
#ifdef NXL_AF_PHASE_HOLD
#include "af_phase_hold.h"
#endif
#ifdef NXL_AF_PHASE_HOLD_CONTRAST
#include "af_phase_eye_contrast.h"
#endif
#ifdef NXL_AF_NORMAL
enum { AF_NORMAL_PERMIT_MS = 240, AF_NORMAL_SAMPLE_MS = 160 };

struct af_normal {
    uint32_t frame, tick, enabled, heartbeat;
    uint32_t cover_frame, cover_tick, cover_position, cover_y_max, cover_y_min;
};
#endif

enum {
#ifdef NXL_AF_FOLLOW_ONLY
    AF_TRIAL_STANDBY_ENABLED = 0,
#else
    AF_TRIAL_STANDBY_ENABLED = 1,
#endif
#ifdef NXL_AF_FOLLOW_JUDGE
    AF_TRIAL_JUDGE_ENABLED = 1,
#else
    AF_TRIAL_JUDGE_ENABLED = AF_TRIAL_STANDBY_ENABLED,
#endif
    AF_TRIAL_SITE = 0x8034385cu,
    AF_TRIAL_STOCK = 0xe59f14d8u,
    AF_TRIAL_INDIRECT = 0xe59ff4d8u,
    AF_TRIAL_LITERAL = 0x80343d3cu,
    AF_TRIAL_LITERAL_STOCK = 0x8074d3d0u,
    AF_CALC_SITE = 0x80348130u,
    AF_CALC_STOCK = 0xe59f1690u,
    AF_CALC_INDIRECT = 0xe59ff690u,
    AF_CALC_LITERAL = 0x803487c8u,
    AF_CALC_LITERAL_STOCK = 0x8074ded0u,
    AF_CALC_OFFSET = 0x80u,
    AF_TRIAL_MARK = 0x4e584146u,
    AF_TRIAL_BYTES = 2048u,
    AF_TRIAL_BLOB = 0x6000u,
#ifdef NXL_AF_FOLLOW_SCAN
    AF_TRIAL_CODE_BYTES = 4096u,
    AF_TRIAL_DATA_LINK = 0xff0u,
    AF_SCAN_CURRENT = 2u, AF_SCAN_INFINITY = 3u,
    AF_SCAN_NEAR_OFFSET = 0xe0u,
    AF_SCAN_INF_OFFSET = 0x140u,
    AF_SCAN_IIR_OFFSET = 0x1a0u,
    AF_SCAN_LIMIT_OFFSET = 0x200u,
#ifdef NXL_AF_LOCAL_STEP
    AF_LOCAL_POLL_OFFSET = 0x2c0u,
#endif
    AF_SCAN_INDIRECT = 0xe51ff004u,
#ifdef NXL_AF_FOLLOW_REVIEW
    AF_REVIEW_OFFSET = 0x260u,
    AF_REVIEW_MS = 75u,
    AF_REVIEW_REARM_MS = 180u,
    AF_REVIEW_SAMPLE_MS = 80u,
    AF_REVIEW_PHASE_MS = 8u,
    AF_REVIEW_STEADY = 1u,
    AF_REVIEW_DEPTH = 2u,
#endif
#elif defined(NXL_AF_PHASE_TRACE)
    AF_TRIAL_CODE_BYTES = 4096u,
    AF_TRIAL_DATA_LINK = 0xff0u,
#else
    AF_TRIAL_CODE_BYTES = AF_TRIAL_BYTES,
    AF_TRIAL_DATA_LINK = 0x7f0u,
#endif
    AF_TRIAL_LIFE_MS = 135000u,
    AF_FOCUS_Y_MAX = 256u,
    AF_FOCUS_Y_MIN = 20u,
#ifdef NXL_AF_FOLLOW_DRIVE
    AF_JUDGE_EVENT_SLOTS = 32u,
#endif
#ifdef NXL_AF_FOLLOW_JUDGE
    AF_PORTRAIT_INVALID_MS = 180u,
#else
    AF_PORTRAIT_INVALID_MS = 120u,
#endif
    AF_HOLD_STANDBY = 1u,
    AF_HOLD_FIRST_PRESS,
    AF_HOLD_RECOVERY,
    AF_HOLD_TRACK,
};

struct dark_restart_hint {
    uint32_t generation, frame, tick;
    int32_t shutter;
    uint32_t defer, y_max, y_min;
    uint32_t until_tick, stage, phase, target, region[6], faces;
};

#ifdef NXL_AF_FOLLOW_DRIVE
struct af_judge_event {
    uint32_t sequence, tick, frame, direction, restart_tick;
};
#endif

#ifdef NXL_AF_FOLLOW_REVIEW
struct af_review_phase {
    uint32_t algorithm, frame, tick, position, difference, small;
};

struct af_review_window {
    uint32_t frame, tick, position, active;
};
#endif

#ifdef NXL_AF_FOLLOW_LOG
enum af_hint_rejection {
    AF_REJECT_TIME, AF_REJECT_FRAME, AF_REJECT_MODE,
    AF_REJECT_STATE, AF_REJECT_REGION, AF_REJECT_CHANGED, AF_REJECTION_COUNT,
};
#endif

struct af_trial_shared {
    uint32_t marker, cookie, started_ms, retired;
    uint32_t calls, deferred;
    struct dark_restart_hint hint;
    uint32_t calculations, first_press_held, recovery_held, tracking_held;
#ifdef NXL_AF_FOLLOW_LOG
    uint32_t rejected[3][AF_REJECTION_COUNT];
#endif
#ifdef NXL_AF_FOLLOW_FIX
    uint32_t portrait_mode;
#endif
#ifdef NXL_AF_FOLLOW_JUDGE
    uint32_t judge_tracking_held, judge_rejected[AF_REJECTION_COUNT];
#endif
#ifdef NXL_AF_FOLLOW_DRIVE
    struct af_judge_event judge_events[AF_JUDGE_EVENT_SLOTS];
#endif
#ifdef NXL_AF_FOLLOW_SCAN
    uint32_t sampled_position, scan_calls[2], scan_eye_held, scan_dark_held[2];
#endif
#ifdef NXL_AF_FOLLOW_REVIEW
    uint32_t review_flags, review_depth_pair;
    struct af_review_phase review_phase;
    struct af_review_window review_window;
    uint32_t review_started, review_calls, review_next_frame, review_expired, review_depth_passed;
#ifdef NXL_AF_FOLLOW_REARM
    uint32_t review_rearmed;
#endif
#ifdef NXL_AF_FOLLOW_REQUEST
    uint32_t review_request_tick, phase_request_tick;
#endif
#endif
#ifdef NXL_AF_LOCAL_STEP
    struct af_local_hint local_hint;
    struct af_local_run local_run;
#endif
#ifdef NXL_AF_PHASE_TRACE
    struct af_phase_trace_state phase_trace;
#endif
#ifdef NXL_AF_PHASE_HOLD
    struct af_phase_hold phase_hold;
#endif
#ifdef NXL_AF_PHASE_HOLD_CONTRAST
    struct af_phase_eye_contrast phase_eye_contrast;
#endif
#ifdef NXL_AF_NORMAL
    struct af_normal normal;
#endif
};

_Static_assert(sizeof(struct af_trial_shared) <= AF_TRIAL_BYTES, "AF shared block overflow");

#ifdef NXL_AF_FOLLOW_FIX
static inline int af_portrait_mode(uint32_t mode)
{
    return mode == 0 || mode == 3;
}
#endif

static inline int af_trial_data_address(uint32_t address)
{
    return !(address & (AF_TRIAL_BYTES - 1u)) && address >= 0x81100000u &&
        address <= 0x94000000u - AF_TRIAL_BYTES;
}

static inline int af_trial_code_address(uint32_t address)
{
#if defined(NXL_AF_FOLLOW_SCAN) || defined(NXL_AF_PHASE_TRACE)
    return af_trial_data_address(address) && address <= 0x83800000u - AF_TRIAL_CODE_BYTES;
#else
    return af_trial_data_address(address) && address < 0x83800000u;
#endif
}

#ifdef NXL_AF_FOLLOW_SCAN
/* Selected branches of processInitialDirectionSelect, before the start call
 * and its transition to waiting for lens motion. */
#ifdef NXL_AF_FOLLOW_REVIEW
#define AF_REVIEW_BRANCH(X) X(0x80343924u, 0xe5d9300du, 0xe2033010u, AF_REVIEW_OFFSET)
#else
#define AF_REVIEW_BRANCH(X)
#endif
#ifdef NXL_AF_LOCAL_STEP
#define AF_LOCAL_BRANCH(X) X(0x80349c94u, 0xe1a00005u, 0xebfffbf2u, AF_LOCAL_POLL_OFFSET)
#else
#define AF_LOCAL_BRANCH(X)
#endif
#define AF_SCAN_BRANCHES(X) \
    X(0x80348e14u, 0xe1a00005u, 0xebffdab2u, AF_SCAN_INF_OFFSET) \
    X(0x80348fd4u, 0xe1a00005u, 0xebffe3a1u, AF_SCAN_NEAR_OFFSET) \
    X(0x80349088u, 0xe5974c80u, 0xe59f1184u, AF_SCAN_IIR_OFFSET) \
    X(0x8034915cu, 0xe3a01012u, 0xe3401004u, AF_SCAN_LIMIT_OFFSET) \
    AF_REVIEW_BRANCH(X) AF_LOCAL_BRANCH(X)

#define AF_SCAN_PAIR(site, word0, word1, offset) {site + 4u, word1}, {site, word0},
static const uint32_t af_scan_words[][2] = {AF_SCAN_BRANCHES(AF_SCAN_PAIR)};
#undef AF_SCAN_PAIR
#endif

static inline uint32_t af_patch_word(uint32_t site, uint32_t base)
{
    if (!af_trial_code_address(base)) return 0;
#ifdef NXL_AF_PHASE_TRACE
#ifdef NXL_AF_NORMAL
    if (site == AF_TRIAL_SITE) return AF_TRIAL_INDIRECT;
    if (site == AF_TRIAL_LITERAL) return base + AF_COVER_JUDGE_OFFSET;
#endif
#define AF_PHASE_WORD(name, at, word0, word1, offset) \
    if (site == at) return AF_PHASE_INDIRECT; \
    if (site == at + 4u) return base + offset;
    AF_PHASE_TRACE_BRANCHES(AF_PHASE_WORD)
#undef AF_PHASE_WORD
#else
    if (site == AF_TRIAL_SITE && AF_TRIAL_JUDGE_ENABLED) return AF_TRIAL_INDIRECT;
    if (site == AF_CALC_SITE) return AF_CALC_INDIRECT;
    if (site == AF_TRIAL_LITERAL && AF_TRIAL_JUDGE_ENABLED) return base;
    if (site == AF_CALC_LITERAL) return base + AF_CALC_OFFSET;
#ifdef NXL_AF_FOLLOW_SCAN
#define AF_SCAN_WORD(at, word0, word1, offset) \
    if (site == at) return AF_SCAN_INDIRECT; \
    if (site == at + 4u) return base + offset;
    AF_SCAN_BRANCHES(AF_SCAN_WORD)
#undef AF_SCAN_WORD
#endif
#endif
    return 0;
}

#endif
