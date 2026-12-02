/* SPDX-License-Identifier: AGPL-3.0-only */
#ifndef PORTRAIT_CAMERA_TIMING_H
#define PORTRAIT_CAMERA_TIMING_H

#include <stdbool.h>
#include <stdint.h>

enum timing_point { ATTEMPT_START, OFFER_READY, SNAPSHOT_COPIED, FRAME_CHECKED,
                    TRACK_DONE, INPUT_READY, INFERENCE_DONE, TIMING_POINTS };
enum map_event { OWNER_REFRESH=1, MAILBOX_CHECK=2, PIXEL_MAP_MISS=4, RANGE_RESCAN=8 };

struct timing_stamp {
    uint64_t wall, cpu, probe_ns;
    int64_t voluntary, involuntary;
};

struct phase_trace {
    struct timing_stamp stamps[TIMING_POINTS];
    unsigned map_flags;
};

struct sched_stamp {
    uint64_t wait_ns, slices;
    bool valid;
};

enum { FACE_INFER_LAST=9 };
struct face_trace {
    struct timing_stamp points[FACE_INFER_LAST+1];
};

struct timing_stamp timing_measure(void);
struct sched_stamp timing_schedstat(int fd);
void timing_face_begin(struct face_trace *trace);
void timing_face_checkpoint(unsigned point);
void timing_face_end(void);
#endif
