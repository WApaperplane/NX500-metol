/* SPDX-License-Identifier: AGPL-3.0-only */
#pragma once
#include <stdint.h>

#if defined(_WIN32)
#define ACQ_API __declspec(dllexport)
#else
#define ACQ_API
#endif

enum { VIEW_W = 528, VIEW_H = 352, VIEW_BYTES = VIEW_W * VIEW_H * 3 / 2,
       VIEW_BOXES = 64, VIEW_TRIES = 2, VIEW_MIN_FOCUS = 18, VIEW_LABELS = 8,
       VIEW_UNCLASSIFIED = -1 };

struct view { int x, y, w, h; };
struct aim_box { float x, y, r, b, score; int label; };
struct view_match {
    struct aim_box seed, subject, head;
    struct view crop, focus;
    int confirmed, head_found;
};
struct view_result {
    struct aim_box boxes[VIEW_BOXES];
    struct view_match matches[VIEW_TRIES];
    uint32_t model_hash[VIEW_TRIES + 1];
    int count, attempts;
};

typedef int (*view_detect)(void *, const uint8_t *, const struct view *,
                          int, const float *, struct aim_box *, uint32_t *);

enum refine_mode { NO_REFINE, FIXED_NEAREST, ADAPTIVE_NEAREST, ADAPTIVE_FILTERED };

enum view_phase { VIEW_SEARCH, VIEW_VERIFY, VIEW_TRACK };
struct view_tracker;
struct view_step {
    struct view focus;
    float correlation;
    int phase, label, has_focus, scans, refines;
};

ACQ_API struct view nxl_zoom(const struct aim_box *seed, int fixed, float context);
ACQ_API int nxl_acquire(view_detect search, void *wide, view_detect refine, void *local,
                        const uint8_t *frame, const float *search_scores, const float *refine_scores,
                        int mode, float context, struct view_result *out);
ACQ_API uint32_t nxl_acquire_hash(const struct view_result *result);
ACQ_API struct view_tracker *nxl_follow_open(void);
ACQ_API void nxl_follow_close(struct view_tracker *state);
ACQ_API int nxl_follow_step(struct view_tracker *state, view_detect search, void *wide,
                            view_detect refine, void *local, const uint8_t *frame,
                            const float *search_scores, const float *refine_scores,
                            float context, struct view_step *out);
