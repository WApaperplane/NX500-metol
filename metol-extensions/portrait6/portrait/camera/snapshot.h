/* SPDX-License-Identifier: AGPL-3.0-only */
#ifndef PORTRAIT_CAMERA_SNAPSHOT_H
#define PORTRAIT_CAMERA_SNAPSHOT_H
#include "frames.h"

enum { SNAPSHOT_ROWS=VIEW_H+VIEW_H/2 };
struct snapshot_span { uint16_t first, end; };
struct snapshot_plan { struct snapshot_span rows[SNAPSHOT_ROWS]; };

static inline void snapshot_add_span(struct snapshot_plan *plan, int row, int first, int end)
{
    if (first<0) first=0;
    if (end>VIEW_W) end=VIEW_W;
    if (first>=end) return;
    /* Round outward for aligned burst copies and complete NV12 chroma pairs. */
    first &= ~7;
    end = (end+7)&~7;
    struct snapshot_span *span=&plan->rows[row];
    if (!span->end || first<span->first) span->first=(uint16_t)first;
    if (end>span->end) span->end=(uint16_t)end;
}
#endif
