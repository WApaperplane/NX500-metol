/* SPDX-License-Identifier: AGPL-3.0-only */
#include "eye_yunet.h"

#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

enum { SIDE = 32, XR = 256, PATCH_BYTES = SIDE * SIDE * 3 };

struct quant_conv {
    const int8_t *weights;
    const int32_t *bias, *gain;
    int input_zero, output_zero, minimum;
};

struct head_scale {
    float step;
    int zero;
};

static int8_t quantize(int32_t value, int i, const struct quant_conv *p)
{
    const int q = (int)(((int64_t)value * p->gain[i] + (1LL << 30)) >> 31);
    return (int8_t)eye_limit(q + p->output_zero, p->minimum, 127);
}

#if defined(__ARM_NEON)
static inline int32x4_t dot16(int32x4_t sum, int8x16_t src, int8x16_t weight)
{
    /* Two int8 products fit in an int16, including the signed activation range. */
    int16x8_t part = vmull_s8(vget_low_s8(src), vget_low_s8(weight));
    part = vmlal_s8(part, vget_high_s8(src), vget_high_s8(weight));
    return vpadalq_s16(sum, part);
}

static inline int32x4_t requant4(int32x4_t v, int i, const struct quant_conv *p)
{
    v = vqrdmulhq_s32(v, vld1q_s32(p->gain + i));
    v = vaddq_s32(v, vdupq_n_s32(p->output_zero));
    return vmaxq_s32(v, vdupq_n_s32(p->minimum));
}

static inline int32x4_t dot_four(const int8_t *src, const int8_t *w, int ci)
{
    int32x4_t a = vdupq_n_s32(0), b = a, c = a, d = a;
    for (int j = 0; j < ci; j += 16) {
        const int8x16_t pixels = vld1q_s8(src + j);
        a = dot16(a, pixels, vld1q_s8(w + j));
        b = dot16(b, pixels, vld1q_s8(w + ci + j));
        c = dot16(c, pixels, vld1q_s8(w + 2 * ci + j));
        d = dot16(d, pixels, vld1q_s8(w + 3 * ci + j));
    }
    const int32x2_t a2 = vadd_s32(vget_low_s32(a), vget_high_s32(a));
    const int32x2_t b2 = vadd_s32(vget_low_s32(b), vget_high_s32(b));
    const int32x2_t c2 = vadd_s32(vget_low_s32(c), vget_high_s32(c));
    const int32x2_t d2 = vadd_s32(vget_low_s32(d), vget_high_s32(d));
    return vcombine_s32(vpadd_s32(a2, b2), vpadd_s32(c2, d2));
}
#endif

static void project(const int8_t *src, int8_t *dst, int ci, int co, const struct quant_conv *p)
{
    int channel = 0;
#if defined(__ARM_NEON)
    for (; channel + 4 <= co; channel += 4) {
        int32x4_t v = dot_four(src, p->weights + channel * ci, ci);
        v = vaddq_s32(v, vld1q_s32(p->bias + channel));
        const int16x4_t words = vqmovn_s32(requant4(v, channel, p));
        const int8x8_t pack = vqmovn_s16(vcombine_s16(words, words));
        const uint32_t bytes = vget_lane_u32(vreinterpret_u32_s8(pack), 0);
        __builtin_memcpy(dst + channel, &bytes, sizeof(bytes));
    }
#endif
    for (; channel < co; ++channel) {
        const int8_t *w = p->weights + channel * ci;
        int32_t dot = p->bias[channel];
#if defined(__ARM_NEON)
        int32x4_t acc = vdupq_n_s32(0);
        for (int j = 0; j < ci; j += 16)
            acc = dot16(acc, vld1q_s8(src + j), vld1q_s8(w + j));
        const int32x2_t pair = vadd_s32(vget_low_s32(acc), vget_high_s32(acc));
        dot += vget_lane_s32(vpadd_s32(pair, pair), 0);
#else
        for (int j = 0; j < ci; ++j)
            dot += src[j] * w[j];
#endif
        dst[channel] = quantize(dot, channel, p);
    }
}

static void pointwise(const int8_t *src, int8_t *dst, int pixels, int ci, int co,
                      const struct quant_conv *p)
{
    for (int i = 0; i < pixels; ++i)
        project(src + i * ci, dst + i * co, ci, co, p);
}

static void stem
(const int8_t *src, int8_t *dst, int width, int height, const struct quant_conv *p)
{
    const int pitch = 3 * (width + 1);
    int8_t pad[pitch * (height + 1)];
    memset(pad, p->input_zero, pitch);
    for (int row = 0; row < height; ++row) {
        int8_t *line = pad + (row+1)*pitch;
        memset(line, p->input_zero, 3);
        memcpy(line+3, src+row*width*3, width*3);
    }
    _Alignas(16) int8_t patch[32] = {0};
    for (int row=0; row<height/2; ++row) {
        const int8_t *line=pad+2*row*pitch;
        for (int col=0; col<width/2; ++col) {
            const int8_t *point=line+6*col;
            memcpy(patch, point, 9);
            memcpy(patch+9, point+pitch, 9);
            memcpy(patch+18, point+2*pitch, 9);
            project(patch,dst,32,16,p);
            dst += 16;
        }
    }
}

static void depthwise(const int8_t *src, int8_t *dst, int width, int height, int channels,
                      const struct quant_conv *p)
{

    const int pitch = (width + 2) * channels;
    int8_t rows[3 * pitch];
    int8_t *a = rows, *b = a + pitch, *c = b + pitch;
    memset(a, p->input_zero, pitch);
    memset(b, p->input_zero, pitch);
    memset(c, p->input_zero, pitch);
    memcpy(b+channels, src, width * channels);
    if (height > 1)
        memcpy(c+channels, src + width*channels, width*channels);
    for (int y=0; y<height; ++y) {
        for (int x=0; x<width; ++x) {
            const int j=x*channels;
            const int8_t *tap[9] = {
                a+j, a+j+channels, a+j+2*channels,
                b+j, b+j+channels, b+j+2*channels,
                c+j, c+j+channels, c+j+2*channels
            };
            int c = 0;
#if defined(__ARM_NEON)
            for (; c + 8 <= channels; c += 8) {
                int32x4_t lo = vld1q_s32(p->bias + c), hi = vld1q_s32(p->bias + c + 4);
                for (int t = 0; t < 8; t += 2) {
                    int16x8_t product = vmull_s8(vld1_s8(tap[t] + c), vld1_s8(p->weights + t * channels + c));
                    product = vmlal_s8(product, vld1_s8(tap[t + 1] + c), vld1_s8(p->weights + (t + 1) * channels + c));
                    lo = vaddw_s16(lo, vget_low_s16(product));
                    hi = vaddw_s16(hi, vget_high_s16(product));
                }
                const int16x8_t last = vmull_s8(vld1_s8(tap[8] + c), vld1_s8(p->weights + 8 * channels + c));
                lo = vaddw_s16(lo, vget_low_s16(last));
                hi = vaddw_s16(hi, vget_high_s16(last));
                const int16x8_t scaled = vcombine_s16(vqmovn_s32(requant4(lo, c, p)),
                                                      vqmovn_s32(requant4(hi, c + 4, p)));
                vst1_s8(dst + c, vqmovn_s16(scaled));
            }
#endif
            for (; c < channels; ++c) {
                int32_t dot = p->bias[c];
                for (int t = 0; t < 9; ++t)
                    dot += tap[t][c] * p->weights[t * channels + c];
                dst[c] = quantize(dot, c, p);
            }
            dst += channels;

        }
        int8_t *old = a;
        a=b; b=c; c=old;
        if (y+2<height)
            memcpy(c+channels, src+(y+2)*width*channels, width*channels);
        else
            memset(c+channels, p->input_zero, width*channels);
    }
}

static void maxpool(const int8_t *src, int8_t *dst, int width, int height, int ch)
{
    for (int y = 0; y < height; y += 2) {
        for (int x = 0; x < width; x += 2) {
            const int8_t *top = src + (y * width + x) * ch;
            const int8_t *bottom = top + width * ch;
            for (int c = 0; c < ch; ++c) {
                int a = top[c] > top[c + ch] ? top[c] : top[c + ch];
                int b = bottom[c] > bottom[c + ch] ? bottom[c] : bottom[c + ch];
                dst[c] = (int8_t)(a > b ? a : b);
            }
            dst += ch;
        }
    }
}

static void add_nearest(const int8_t *fine, const int8_t *coarse, int8_t *dst, int width, int height, int ch,
                        int fine_gain, int coarse_gain, int offset)
{
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const int8_t *b = coarse + (y / 2 * (width / 2) + x / 2) * ch;
            for (int c = 0; c < ch; ++c) {
                const int q = (fine[c] * fine_gain + b[c] * coarse_gain + offset + 16384) >> 15;
                dst[c] = (int8_t)eye_limit(q, -128, 127);
            }
            fine += ch;
            dst += ch;
        }
    }
}

