/* SPDX-License-Identifier: AGPL-3.0-only */

#define RVF_AVI_HEADER_CAP 65536u
#define RVF_AVI_ALIGN_MS 4000ull
#define RVF_AVI_ALIGN_BYTES (2u * RVF_FRAME_CAP)

struct rvf_avi_reader {
    int alignment;
    unsigned long long alignment_at;
    size_t discarded;
    int header, frame_seen, odd_pad, seeking, aligned;
};

static int rvf_video_tag(const unsigned char *p)
{
    return !memcmp(p, "00dc", 4) || !memcmp(p, "00db", 4);
}

static void rvf_avi_discard(unsigned char *buffer, size_t *used, size_t bytes)
{
    *used -= bytes;
    memmove(buffer, buffer + bytes, *used);
}

/* A restart can leave an interrupted chunk on a still-connected socket.
 * Resume at a complete AVI header or a complete JPEG in a valid video chunk. */
static int rvf_avi_find_boundary(const unsigned char *buffer, size_t used, size_t *discard)
{
    size_t keep = used > 11 ? used - 11 : 0;
    for (size_t offset = 0; offset + 8 <= used; offset++) {
        const unsigned char *p = buffer + offset;
        size_t available = used - offset;
        if (!memcmp(p, "RIFF", 4)) {
            if (available < 12 || memcmp(p + 8, "AVI ", 4)) continue;
            struct rvf_avi header;
            size_t end = 0;
            int valid = rvf_avi_header(p, available, &header, &end);
            if (valid > 0 && end <= RVF_AVI_HEADER_CAP) {
                *discard = offset;
                return 1;
            }
            if (!valid && available < RVF_AVI_HEADER_CAP && offset < keep) keep = offset;
        } else if (available >= 10 && rvf_video_tag(p) && p[8] == 0xff && p[9] == 0xd8) {
            uint32_t size = rvf_le32(p + 4);
            if (size < 16 || size > RVF_FRAME_CAP) continue;
            if (available < 8u + size) {
                if (offset < keep) keep = offset;
            } else if (rvf_jpeg(p + 8, size, rvf.width, rvf.height)) {
                *discard = offset;
                return 2;
            }
        }
    }
    *discard = keep;
    return 0;
}

static int rvf_avi_seek(struct rvf_avi_reader *reader)
{
    if (!reader->frame_seen) return 0;
    if (!reader->alignment) {
        reader->alignment = 1;
        reader->alignment_at = monotime();
        reader->discarded = 0;
        if (remote) __atomic_store_n(&remote->recovering, 1, __ATOMIC_RELEASE);
        rvf.state = RVF_STARTING;
    }
    reader->seeking = 1;
    reader->odd_pad = 0;
    return 1;
}

static const char *rvf_avi_read(struct rvf_avi_reader *reader, unsigned char *buffer, size_t *used)
{
    while (*used && !stopping) {
        if (reader->alignment && monotime() - reader->alignment_at >= RVF_AVI_ALIGN_MS)
            return "STOCK_AVI_ALIGNMENT_TIMEOUT";
        if (reader->seeking) {
            size_t drop = 0;
            int found = rvf_avi_find_boundary(buffer, *used, &drop);
            if (drop > RVF_AVI_ALIGN_BYTES - reader->discarded) return "STOCK_AVI_ALIGNMENT_LIMIT";
            reader->discarded += drop;
            rvf_avi_discard(buffer, used, drop);
            if (!found) return NULL;
            reader->header = found == 2;
            reader->seeking = 0;
        }
        if (!reader->header) {
            struct rvf_avi header;
            size_t bytes = 0;
            int valid = rvf_avi_header(buffer, *used, &header, &bytes);
            if (valid < 0 || bytes > RVF_AVI_HEADER_CAP || (!valid && *used >= RVF_AVI_HEADER_CAP))
                return "STOCK_AVI_UNSUPPORTED";
            if (!valid) return NULL;
            rvf.width = header.width;
            rvf.height = header.height;
            rvf.usec = header.usec;
            strcpy(rvf.codec, header.codec);
            rvf_avi_discard(buffer, used, bytes);
            reader->header = 1;
            continue;
        }
        if (reader->odd_pad) {
            reader->odd_pad = 0;
            if (!buffer[0]) { rvf_avi_discard(buffer, used, 1); continue; }
        }
        if (*used < 8) return NULL;
        uint32_t size = rvf_le32(buffer + 4);
        int video = rvf_video_tag(buffer);
        int ancillary = !memcmp(buffer, "JUNK", 4) || !memcmp(buffer, "01wb", 4);
        const char *error = NULL;
        if (!memcmp(buffer, "RIFF", 4)) error = "STOCK_AVI_RESTART_HEADER";
        else if (size > RVF_FRAME_CAP) error = "STOCK_AVI_CHUNK_INVALID";
        else if (!video && !ancillary) error = "STOCK_AVI_CHUNK_UNSUPPORTED";
        else if (*used < 8u + size) return NULL;
        else if (video && size && !rvf_jpeg(buffer + 8, size, rvf.width, rvf.height)) error = "STOCK_JPEG_INVALID";
        if (error) {
            if (!rvf_avi_seek(reader)) return error;
            continue;
        }
        if (video && size) {
            unsigned long long now = monotime();
            if (!rvf.frames) rvf.first_frame = now;
            rvf.frames++;
            rvf.last_frame = now;
            rvf.bytes += size;
            rvf.state = RVF_STREAMING;
            if (!rvf_snapshot_publish(buffer + 8, size)) return "STOCK_JPEG_PUBLICATION_FAILED";
            reader->frame_seen = 1;
        }
        rvf_avi_discard(buffer, used, 8u + size);
        reader->odd_pad = size & 1u;
        if (reader->alignment && video && size) {
            reader->aligned = 1;
            return NULL;
        }
    }
    return NULL;
}
