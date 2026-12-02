#ifndef PORTRAIT_MODEL_BOX_H
#define PORTRAIT_MODEL_BOX_H
#include <stdint.h>

enum { PORTRAIT_CENTER_X = 53, PORTRAIT_CENTER_Y = 35, PORTRAIT_CENTER_W = 422, PORTRAIT_CENTER_H = 282 };

struct portrait_view { int left, top, width, height; };

struct portrait_box {
    float x, y, right, bottom, eyes[4];
    uint32_t score;
};

#endif
