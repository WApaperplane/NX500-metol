/* SPDX-License-Identifier: AGPL-3.0-only */
#include <stddef.h>
#include "portrait-eyes.h"
#include "../eye_visibility.h"

enum { AF_WIDTH = 528, AF_HEIGHT = 352, EYE_CANDIDATES = 10 };

struct portrait_search;
extern struct portrait_search *portrait64_alloc(void);
extern void portrait64_prepare_region(struct portrait_search *, const uint8_t *, const int32_t [3]);
extern unsigned portrait64_evaluate(struct portrait_search *, struct portrait_box *, float (*)[6]);

static _Thread_local struct portrait_search *model;

static float overlap(struct portrait_box box, struct eye_box face)
{
    float left = box.x > face.x ? box.x : face.x, top = box.y > face.y ? box.y : face.y;
    float right = box.right < face.x + face.w ? box.right : face.x + face.w;
    float bottom = box.bottom < face.y + face.h ? box.bottom : face.y + face.h;
    if (right <= left || bottom <= top) return 0;
    float intersection = (right-left)*(bottom-top);
    return intersection / ((box.right-box.x)*(box.bottom-box.y) + face.w*face.h - intersection);
}

bool portrait_same_single_face(struct eye_box previous, struct eye_box face)
{
    if (previous.w < 32 || previous.h < 32 || face.w < 32 || face.h < 32)
        return false;
    struct portrait_box box = {.x=previous.x, .y=previous.y,
        .right=previous.x+previous.w, .bottom=previous.y+previous.h};
    int width = previous.w < face.w ? previous.w : face.w;
    int height = previous.h < face.h ? previous.h : face.h;
    return eye_abs(2*(face.x-previous.x)+face.w-previous.w) <= width/2 &&
           eye_abs(2*(face.y-previous.y)+face.h-previous.h) <= height/2 &&
           overlap(box,face) >= .55f;
}

static bool eye_valid(struct portrait_box face, struct portrait_point eye, struct eye_box parent)
{
    return eye.x >= face.x+2 && eye.x <= face.right-2 && eye.y >= face.y+2 &&
           eye.y <= face.y+.69f*(face.bottom-face.y) && eye.x >= 0 && eye.x < AF_WIDTH &&
           eye.y >= 0 && eye.y < AF_HEIGHT &&
           eye_box_at_point(parent, (int)(eye.x+.5f), (int)(eye.y+.5f), &(struct eye_box){0});
}

static bool measure_eyes(const uint8_t *frame, struct eye_box face, int padding,
                         struct eye_point eyes[2], float *right_advantage, struct eye_box *confirmed)
{
    eyes[0] = eyes[1] = (struct eye_point){0};
    if (right_advantage) *right_advantage = 0;
    if (!frame || !eye_box_in_frame(face, AF_WIDTH, AF_HEIGHT)) return false;
    if (!model) model = portrait64_alloc();
    if (!model) return false;
    int side = face.w >= face.h ? face.w : face.h;
    int span = (side * padding + 50) / 100;
    int32_t crop[3] = {face.x + (face.w-span)/2, face.y + (face.h-span)/2, span};
    struct portrait_box detections[EYE_CANDIDATES];
    float features[EYE_CANDIDATES][6];
    portrait64_prepare_region(model, frame, crop);
    unsigned count = portrait64_evaluate(model, detections, features);
    float sx = (float)span/AF_WIDTH, sy = (float)span/AF_HEIGHT;
    float best = .35f;
    int found = -1;
    for (unsigned i = 0; i < count; ++i) {
        struct portrait_box *box = &detections[i];
        box->x = crop[0] + box->x*sx;
        box->right = crop[0] + box->right*sx;
        box->y = crop[1] + box->y*sy;
        box->bottom = crop[1] + box->bottom*sy;
        float match = overlap(*box, face);
        if (match >= best) { best = match; found = (int)i; }
    }
    if (found < 0) return false;

    struct portrait_box box = detections[found];
    float *points = features[found];
    for (unsigned i = 0; i < 6; i += 2) {
        points[i] = crop[0] + points[i]*sx;
        points[i+1] = crop[1] + points[i+1]*sy;
    }
    struct portrait_point pos[2];
    int mask = 0;
    for (unsigned i = 0; i < 2; ++i) {
        pos[i] = (struct portrait_point){crop[0]+box.eyes[2*i]*sx, crop[1]+box.eyes[2*i+1]*sy};
        if (eye_valid(box,pos[i],face)) {
            eyes[i] = (struct eye_point){(int)(pos[i].x+.5f), (int)(pos[i].y+.5f), true};
            mask |= 1 << i;
        }
    }
    if (right_advantage)
        *right_advantage = portrait_eye_advantage(frame, box, points, pos[0], pos[1], mask, AF_WIDTH, AF_HEIGHT);
    if (confirmed && mask) {
        int left = (int)(box.x+.5f), top = (int)(box.y+.5f);
        *confirmed = (struct eye_box){left, top, (int)(box.right+.5f)-left, (int)(box.bottom+.5f)-top};
    }
    return mask != 0;
}

bool portrait_refine_eyes(const uint8_t *frame, struct eye_box face,
                         struct eye_point eyes[2], float *right_advantage)
{
    return measure_eyes(frame, face, 105, eyes, right_advantage, NULL);
}

#ifdef NXL_PORTRAIT_FACE_RECALL
bool portrait_confirm_face(const uint8_t *frame, struct eye_box proposal, struct eye_box *confirmed)
{
    struct eye_point eyes[2];
    return measure_eyes(frame, proposal, 125, eyes, NULL, confirmed) &&
           eye_box_in_frame(*confirmed, AF_WIDTH, AF_HEIGHT) && confirmed->w >= 32 && confirmed->h >= 32;
}
#endif

void portrait_side_reset(struct portrait_side *state)
{
    *state = (struct portrait_side){.selected=-1,.pending=-1};
}

int portrait_side_update(struct portrait_side *state, struct eye_box face,
                         const struct eye_point eyes[2], float advantage, uint64_t now)
{
    if (!eyes[0].valid && !eyes[1].valid) {
        state->pending = -1;
        state->frontal = 0;
        return -1;
    }
    if (state->selected < 0) {
        state->selected = !eyes[0].valid || (eyes[1].valid && advantage >= .42f);
        state->last_change = now;
        return state->selected;
    }
    int other = 1-state->selected;
    bool current = eyes[state->selected].valid;
    float span = face.w < face.h ? face.w : face.h;
    float x = (eyes[other].x-face.x)/span, y = (eyes[other].y-face.y)/span;
    float dx = x-state->pending_x, dy = y-state->pending_y;
    bool consecutive = state->pending == other && now-state->pending_at <= 1250000000ULL &&
                       dx*dx+dy*dy <= .12f*.12f;
    float evidence = other ? advantage : -advantage;
    bool confirming = eyes[other].valid && (!current || evidence >= (consecutive ? .28f : .42f));
    state->frontal = state->selected == 1 && eyes[0].valid && eyes[1].valid &&
        advantage > -.14f && advantage < .14f ? state->frontal + 1 : 0;
    if (now-state->last_change >= 250000000ULL && ((confirming && consecutive) || state->frontal >= 3)) {
        state->selected = other;
        state->last_change = now;
        state->pending = -1;
        state->frontal = 0;
        return other;
    }
    state->pending = confirming ? other : -1;
    state->pending_at = now;
    state->pending_x = x;
    state->pending_y = y;
    return current ? state->selected : -1;
}
