#ifndef PORTRAIT_CAMERA_FRAMES_H
#define PORTRAIT_CAMERA_FRAMES_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../../tracking/full_view/acquire.h"

enum frame_result { FRAME_OK, FRAME_SAME, FRAME_INACTIVE, FRAME_PENDING, FRAME_UNMAPPED,
                    FRAME_CHANGED, FRAME_READ_FAILED, FRAME_OWNER_GONE, FRAME_RESULT_COUNT };

struct frame_mark {
    uint32_t sequence, completed, mode[2];
};

enum { PIXEL_MAP_LIMIT=16 };
struct ram_range { uint64_t start, end; };
struct pixel_map {
    void *mapping;
    size_t length;
    uint32_t address;
};

struct frame_reader {
    int fd;
    unsigned pid;
    uint64_t birth, checked_at;
    uint32_t mailbox;
    unsigned replace;
    struct pixel_map pixels[PIXEL_MAP_LIMIT];
    struct ram_range *ranges;
    size_t range_count, range_capacity;
    unsigned map_hits, map_opens, map_scans, map_revoked;
    bool have;
    struct frame_mark last;
};

typedef void (*frame_sample_fn)(void *, const uint8_t *,const struct frame_mark *);
struct phase_trace;
bool reader_camera_owner(unsigned pid, uint64_t birth);
bool reader_open(struct frame_reader *r, unsigned pid, uint64_t birth);
void reader_close(struct frame_reader *r);
enum frame_result reader_take(struct frame_reader *r, uint64_t now, frame_sample_fn sample,
                              void *context, struct frame_mark *mark, struct phase_trace *trace);
#endif
