/* SPDX-License-Identifier: AGPL-3.0-only */
#ifndef NX500_PORTRAIT_GAP_H
#define NX500_PORTRAIT_GAP_H

#include "eye_policy.h"
#include "../../tracking/luma_match.h"

enum { PORTRAIT_WIDTH = 528, PORTRAIT_HEIGHT = 352, PORTRAIT_GAP_FRAMES = 3 };

struct portrait_gap {
    struct pattern face_pixels, eye_pixels;
    struct eye_box face, eye;
    uint64_t observed_at;
    uint32_t frame;
};

static inline void portrait_gap_remember(struct portrait_gap *gap, const uint8_t *image,
                                         struct eye_box face, struct eye_box eye,
                                         uint32_t frame, uint64_t now)
{
    gap->face = face;
    gap->eye = eye;
    gap->frame = frame;
    gap->observed_at = now;
    gap->face_pixels = luma_pattern(image, PORTRAIT_WIDTH, PORTRAIT_HEIGHT,
        face.x + .5f*face.w, face.y + .5f*face.h, face.w, face.h);
    gap->eye_pixels = luma_pattern(image, PORTRAIT_WIDTH, PORTRAIT_HEIGHT,
        eye.x + .5f*eye.w, eye.y + .5f*eye.h, eye.w, eye.h);
}

static inline bool portrait_gap_match(const struct portrait_gap *gap, const uint8_t *image,
                                      uint32_t frame, uint64_t now, struct eye_box *face,
                                      struct eye_box *eye)
{
    uint32_t distance = frame - gap->frame;
    if (!gap->observed_at || now <= gap->observed_at || now-gap->observed_at > 120000000u ||
        !distance || distance > PORTRAIT_GAP_FRAMES)
        return false;

    int fx, fy, ex, ey;
    if (luma_align(&gap->face_pixels, image, 0, 0, 9, &fx, &fy) < .88f)
        return false;
    int dx = fx-gap->face_pixels.x, dy = fy-gap->face_pixels.y;
    if (luma_align(&gap->eye_pixels, image, dx, dy, 3, &ex, &ey) < .90f)
        return false;
    int eye_dx = ex-gap->eye_pixels.x, eye_dy = ey-gap->eye_pixels.y;
    if (eye_abs(eye_dx-dx) > 2 || eye_abs(eye_dy-dy) > 2)
        return false;

    *face = gap->face;
    face->x += dx;
    face->y += dy;
    *eye = gap->eye;
    eye->x += eye_dx;
    eye->y += eye_dy;
    return eye_box_in_frame(*face, PORTRAIT_WIDTH, PORTRAIT_HEIGHT) && eye_in_face(*eye, *face);
}

#endif
