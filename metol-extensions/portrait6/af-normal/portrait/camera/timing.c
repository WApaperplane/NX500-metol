/* SPDX-License-Identifier: AGPL-3.0-only */
#define _GNU_SOURCE
#include <inttypes.h>
#include <stdio.h>
#include <sys/resource.h>
#include "../../tracking/gpu/camera/field.h"
#include "timing.h"

static struct face_trace *face_trace;

void timing_face_checkpoint(unsigned point)
{
    if (face_trace) face_trace->points[point]=timing_measure();
}

void timing_face_begin(struct face_trace *trace)
{
    face_trace=trace;
    timing_face_checkpoint(0);
}

void timing_face_end(void)
{
    timing_face_checkpoint(FACE_INFER_LAST);
    face_trace=NULL;
}

struct timing_stamp timing_measure(void)
{
    struct timing_stamp stamp={.wall=clock_ns(CLOCK_MONOTONIC),.voluntary=-1,.involuntary=-1};
    stamp.cpu=clock_ns(CLOCK_PROCESS_CPUTIME_ID);
    struct rusage usage;
    if (!getrusage(RUSAGE_SELF,&usage)) {
        stamp.voluntary=usage.ru_nvcsw;
        stamp.involuntary=usage.ru_nivcsw;
    }
    stamp.probe_ns=clock_ns(CLOCK_MONOTONIC)-stamp.wall;
    return stamp;
}

struct sched_stamp timing_schedstat(int fd)
{
    struct sched_stamp stamp={0};
    if (fd<0) return stamp;
    char bytes[96];
    ssize_t length=pread(fd,bytes,sizeof bytes-1,0);
    if (length<1) return stamp;
    bytes[length]='\0';
    uint64_t running;
    stamp.valid=sscanf(bytes,"%" SCNu64 " %" SCNu64 " %" SCNu64,
                       &running,&stamp.wait_ns,&stamp.slices)==3;
    return stamp;
}
