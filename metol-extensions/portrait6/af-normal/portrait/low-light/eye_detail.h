/* SPDX-License-Identifier: AGPL-3.0-only */
#ifndef NXL_AF_EYE_DETAIL_H
#define NXL_AF_EYE_DETAIL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { EYE_DETAIL_EDGE = 48, EYE_DETAIL_BLOCKS = EYE_DETAIL_EDGE / 2 };

struct eye_detail {
    unsigned mean_q8, p10, p90, diagonal_mad, floor_energy, near_energy, far_energy;
    unsigned ratio_q10, usable;
};

static unsigned detail_percentile(const uint16_t *histogram, unsigned count, unsigned rank)
{
    unsigned seen = 0;
    for (unsigned i = 0; i < count; ++i) {
        seen += histogram[i];
        if (seen >= rank) return i;
    }
    return 0;
}

static uint32_t detail_squared_difference(unsigned a, unsigned b)
{
    int difference = (int)a - (int)b;
    return (uint32_t)(difference * difference);
}

/* Compare contrast at two spatial scales after subtracting the estimated
 * variance of two disjoint 2x2 sums. The diagonal Haar response supplies a
 * conservative noise estimate. Log the inputs as well as the ratio, since
 * an ISP-denoised luma plane can depart from the independent-noise model. */
static struct eye_detail measure_eye_detail(const uint8_t *pixels, unsigned stride,
                                            unsigned width, unsigned height)
{
    struct eye_detail result = {0};
    if (width < 8 || height < 8 || width > EYE_DETAIL_EDGE || height > EYE_DETAIL_EDGE || stride < width)
        return result;

    uint16_t blocks[EYE_DETAIL_BLOCKS][EYE_DETAIL_BLOCKS];
    uint16_t luma[256] = {0}, diagonal[511] = {0};
    uint32_t sum = 0, near = 0, far = 0;
    const unsigned nx = width / 2, ny = height / 2;
    for (unsigned y = 0; y < ny; ++y) {
        const uint8_t *row = pixels + 2 * y * stride;
        for (unsigned x = 0; x < nx; ++x) {
            unsigned a = row[2 * x], b = row[2 * x + 1];
            unsigned c = row[stride + 2 * x], d = row[stride + 2 * x + 1];
            ++luma[a]; ++luma[b]; ++luma[c]; ++luma[d];
            int hh = (int)(a + d) - (int)(b + c);
            ++diagonal[hh < 0 ? -hh : hh];
            unsigned block = a + b + c + d;
            blocks[y][x] = (uint16_t)block;
            sum += block;
        }
    }
    for (unsigned y = 0; y + 2 < ny; ++y) {
        for (unsigned x = 0; x + 2 < nx; ++x) {
            near += detail_squared_difference(blocks[y][x], blocks[y][x + 1]);
            near += detail_squared_difference(blocks[y][x], blocks[y + 1][x]);
            far += detail_squared_difference(blocks[y][x], blocks[y][x + 2]);
            far += detail_squared_difference(blocks[y][x], blocks[y + 2][x]);
        }
    }

    const unsigned cells = nx * ny, count = 4 * cells;
    const unsigned gradients = 2 * (nx - 2) * (ny - 2);
    result.mean_q8 = (sum * 256 + count / 2) / count;
    result.p10 = detail_percentile(luma, 256, (count + 9) / 10);
    result.p90 = detail_percentile(luma, 256, (9 * count + 9) / 10);
    result.diagonal_mad = detail_percentile(diagonal, 511, (cells + 1) / 2);
    const unsigned m = result.diagonal_mad;
    result.floor_energy = (9 * m * m + 1) / 2;
    result.near_energy = near / gradients;
    result.far_energy = far / gradients;
    const unsigned floor = result.floor_energy;
    const unsigned near_signal = result.near_energy > floor ? result.near_energy - floor : 0;
    const unsigned far_signal = result.far_energy > floor ? result.far_energy - floor : 0;
    if (far_signal && result.p90 >= result.p10 + 6 && far_signal >= 16 && far_signal >= 2 * floor) {
        result.ratio_q10 = (1024 * near_signal + far_signal / 2) / far_signal;
        result.usable = 1;
    }
    return result;
}

static int detail_block_sum(const uint8_t *pixel, unsigned stride)
{
    return pixel[0] + pixel[1] + pixel[stride] + pixel[stride + 1];
}

/* Signed gradients have to agree in the same place across distinct view
 * frames. A single frame with spatially correlated noise can look sharp. */
static unsigned eye_detail_repeatability(const uint8_t *first, const uint8_t *next,
                                         unsigned stride, unsigned width, unsigned height)
{
    if (width < 8 || height < 8 || width > EYE_DETAIL_EDGE || height > EYE_DETAIL_EDGE || stride < width)
        return 0;
    int32_t dot = 0;
    uint32_t energy = 0;
    for (unsigned y = 0; y + 3 < height; y += 2) {
        for (unsigned x = 0; x + 3 < width; x += 2) {
            const uint8_t *a = first + stride * y + x, *b = next + stride * y + x;
            const int u = detail_block_sum(a, stride), v = detail_block_sum(b, stride);
            const unsigned offsets[] = {2, 2 * stride};
            for (unsigned i = 0; i < 2; ++i) {
                const int da = detail_block_sum(a + offsets[i], stride) - u;
                const int db = detail_block_sum(b + offsets[i], stride) - v;
                dot += da * db;
                energy += (uint32_t)(da * da + db * db);
            }
        }
    }
    return dot > 0 ? (unsigned)(((uint64_t)dot * 2048 + energy / 2) / energy) : 0;
}

#endif
