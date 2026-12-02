#ifndef NX500_NATIVE_PORTRAIT_EYES_H
#define NX500_NATIVE_PORTRAIT_EYES_H

#include "eye_policy.h"

struct portrait_side {
    int selected, pending;
    unsigned frontal;
    uint64_t last_change, pending_at;
    float pending_x, pending_y;
};

void portrait_side_reset(struct portrait_side *state);
int portrait_side_update(struct portrait_side *state, struct eye_box face,
                         const struct eye_point eyes[2], float right_advantage, uint64_t now);
bool portrait_refine_eyes(const uint8_t *frame, struct eye_box face,
                         struct eye_point eyes[2], float *right_advantage);
#ifdef NXL_PORTRAIT_FACE_RECALL
bool portrait_confirm_face(const uint8_t *frame, struct eye_box proposal, struct eye_box *confirmed);
#endif
bool portrait_same_single_face(struct eye_box previous, struct eye_box face);

#endif
