#ifndef NX500_NATIVE_FACE_BRIDGE_H
#define NX500_NATIVE_FACE_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>

struct portrait_timing {
    unsigned samples, wall_p50_ms, wall_p95_ms, wall_peak_us, over_30ms;
    unsigned cpu_samples, cpu_p95_ms;
};

struct portrait_clock { uint64_t wall, cpu; };

void nxl_portrait_begin(const uint8_t *frame);
void nxl_portrait_end(void);
bool nxl_portrait_searched(void);
struct portrait_timing nxl_portrait_timing(void);
#ifdef NXL_PORTRAIT_FACE_RECALL
struct eye_box;
void nxl_portrait_request_recovery(const struct eye_box *face, uint64_t now);
void nxl_portrait_clear_recovery(void);
#endif
#ifdef NXL_PORTRAIT_FACE_HOLD
void nxl_portrait_keep_face(const struct eye_box *face, uint64_t now, bool measured);
#endif
#ifdef NXL_PORTRAIT_RECALL_TIMING
struct portrait_clock nxl_portrait_clock(void);
void nxl_portrait_eye_elapsed(struct portrait_clock start, uint64_t wall_done, bool refined);
struct portrait_clock nxl_portrait_callback_begin(bool active);
void nxl_portrait_callback_elapsed(struct portrait_clock start);
int nxl_portrait_format_timing(char *out, unsigned capacity);
#endif

#endif
