#ifndef NX500_PORTRAIT_EYE_VISIBILITY_H
#define NX500_PORTRAIT_EYE_VISIBILITY_H

#include <stdint.h>
#include "model_box.h"

struct portrait_point { float x, y; };

static inline float portrait_limit(float value, float low, float high)
{
    return value < low ? low : value > high ? high : value;
}

static inline float portrait_eye_detail(const uint8_t *frame, struct portrait_point point,
                                        float width, int stride, int height)
{
    int x = (int)(point.x + .5f), y = (int)(point.y + .5f);
    int rx = (int)portrait_limit((int)(width * .045f + .5f), 2, 6);
    int ry = (int)portrait_limit((int)(rx * .55f + .5f), 1, 4);
    int left = (int)portrait_limit(x - rx, 0, stride - 1);
    int right = (int)portrait_limit(x + rx, 0, stride - 1);
    int top = (int)portrait_limit(y - ry, 0, height - 1);
    int bottom = (int)portrait_limit(y + ry, 0, height - 1);
    int low = 255, high = 0;
    for (int j = top; j <= bottom; ++j)
        for (int i = left; i <= right; ++i) {
            int value = frame[j * stride + i];
            if (value < low) low = value;
            if (value > high) high = value;
        }
    return portrait_limit(high - low, 0, 32) / 32.f;
}

/* Positive favors the eye on the right side of the image. Projecting the
 * nose and the mouth on the eye line keeps moderate roll out of the score. */
static inline float portrait_eye_advantage(const uint8_t *frame, struct portrait_box face,
                                           const float points[6], struct portrait_point left,
                                           struct portrait_point right, int valid,
                                           int stride, int height)
{
    if (valid != 3)
        return valid == 2 ? 1.f : valid == 1 ? -1.f : 0.f;
    float x = right.x - left.x, y = right.y - left.y, d = x*x + y*y;
    float cx = (left.x + right.x)*.5f, cy = (left.y + right.y)*.5f;
    float width = face.right - face.x, minimum = width*.13f;
    if (minimum < 7) minimum = 7;
    if (d < minimum*minimum || points[0] < face.x - 2 || points[0] > face.right + 2 ||
        points[1] < face.y || points[1] > face.bottom)
        return 0;
    float nose = -2*((points[0]-cx)*x + (points[1]-cy)*y)/d;
    float mouth = -2*(((points[2]+points[4])*.5f-cx)*x + ((points[3]+points[5])*.5f-cy)*y)/d;
    float spatial = .85f*portrait_limit(nose,-1,1) + .15f*portrait_limit(mouth,-1,1);
    if (nose * mouth < 0 && (mouth < -.28f || mouth > .28f)) spatial *= .60f;
    return spatial + .30f*(face.right - right.x - (left.x - face.x))/width +
           .06f*(portrait_eye_detail(frame, right, width, stride, height) -
                 portrait_eye_detail(frame, left, width, stride, height));
}

#endif
