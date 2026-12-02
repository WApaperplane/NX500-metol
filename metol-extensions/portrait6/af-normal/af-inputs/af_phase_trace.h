/* Decode the small phase and lens records already written by stock CAFLogger. */
#ifndef AF_PHASE_TRACE_H
#define AF_PHASE_TRACE_H

enum { TRACE_PHASE = 6, TRACE_FRAME = 10, TRACE_LENS = 19, TRACE_PHASE_RECORD_LIMIT = 1024 };

struct phase_record {
    uint32_t tick, offset, seen_ms, frame_or_aux;
    unsigned type;
    uint32_t data[10];
};

static struct phase_record phase_records[TRACE_PHASE_RECORD_LIMIT];
static unsigned phase_record_count, phase_record_dropped, phase_lens_without_frame;

__attribute__((noinline)) static void collect_phase_records(const uint32_t *words, unsigned bytes,
                                                            uint32_t offset, uint32_t ms, uint32_t floor)
{
    for (unsigned at = 0; at + TRACE_HEADER_BYTES <= bytes; at += 4) {
        const uint32_t *head = words + at / 4;
        unsigned type = head[1] & 0xffffu, length = head[1] >> 16;
        uint32_t tick = head[2];
        if (head[0] != TRACE_MAGIC || tick < 1000 || tick < floor || length > bytes - at - TRACE_HEADER_BYTES ||
            !((type == TRACE_PHASE && length == 20) || (type == TRACE_LENS && length == 40))) continue;
        if (type == TRACE_LENS) {
            /* Type 0x13 is written right after the type 0x0a frame marker. An interleaved
             * or truncated pair is useful coverage evidence but cannot supply a threshold. */
            const uint32_t *previous = at >= TRACE_HEADER_BYTES ? head - 4 : NULL;
            if (!previous || previous[0] != TRACE_MAGIC || previous[1] != TRACE_FRAME ||
                previous[3] != head[3] || previous[2] > tick || tick - previous[2] > 40) {
                ++phase_lens_without_frame;
                continue;
            }
        }
        unsigned i = 0;
        for (; i < phase_record_count; ++i) {
            const struct phase_record *r = &phase_records[i];
            if (r->tick == tick && r->offset == offset + at && r->type == type) break;
        }
        if (i != phase_record_count) continue;
        if (phase_record_count == TRACE_PHASE_RECORD_LIMIT) { ++phase_record_dropped; continue; }
        struct phase_record *r = &phase_records[phase_record_count++];
        *r = (struct phase_record){.tick = tick, .offset = offset + at, .seen_ms = ms,
                                   .frame_or_aux = head[3], .type = type};
        memcpy(r->data, head + 4, length);
    }
}

static unsigned phase_halfword(const unsigned char *data)
{
    return data[0] | (unsigned)data[1] << 8;
}

static void print_phase_records(uint32_t first_ms)
{
    printf("# trace_phase_record_count=%u\n# trace_phase_record_dropped=%u\n# trace_lens_unpaired_reads=%u\n",
           phase_record_count, phase_record_dropped, phase_lens_without_frame);
    puts("# phase_record_columns=observed_ms\trtos_ms\ttrace_offset\theader_aux\tgrid\tphase_position\tphase_result\tstage\tlens_reported\tlens_cache");
    puts("# lens_frame_columns=observed_ms\trtos_ms\ttrace_offset\tlogger_frame\tprogram\tproperty_1000f\tproperty_10020\tlens_reported\tlens_other\tpulse_factor_bits");
    for (unsigned i = 0; i < phase_record_count; ++i) {
        const struct phase_record *r = &phase_records[i];
        if (r->seen_ms < first_ms) continue;
        const unsigned char *p = (const unsigned char *)r->data;
        if (r->type == TRACE_PHASE) {
            printf("# phase_record\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\n",
                   r->seen_ms, r->tick, r->offset, r->frame_or_aux, phase_halfword(p), phase_halfword(p + 2),
                   p[9], p[10], phase_halfword(p + 16), phase_halfword(p + 18));
        } else {
            printf("# lens_frame\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%08x%08x\n",
                   r->seen_ms, r->tick, r->offset, r->frame_or_aux, phase_halfword(p), p[4], phase_halfword(p + 24),
                   phase_halfword(p + 28), phase_halfword(p + 30), r->data[9], r->data[8]);
        }
    }
}

#endif
