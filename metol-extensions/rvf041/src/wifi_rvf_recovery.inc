/* SPDX-License-Identifier: AGPL-3.0-only */

#define RVF_STREAM_RECOVERY_MS 10000ull

static int rvf_stream_url(const unsigned char *info, struct rvf_url *stream)
{
    char url[224];
    return (rvf_xml_value((const char *)info, "QualityHighUrl", url, sizeof url) && media_url(url, stream)) ||
        (rvf_xml_value((const char *)info, "QualityHighMjpgUrl", url, sizeof url) && media_url(url, stream));
}

static int rvf_resume_owner(const struct identity *id)
{
    return physical_usb() == 0 && wire_process(rvf.server, rvf.server_tick, RVF_EXE) &&
        nxl_rvf_process(rvf.camera, rvf.camera_tick, NXL_RVF_UI_CAMERA) && identity_still_present(id);
}

static int rvf_resume_ports(void)
{
    uint32_t mode;
    int active = rvf_native_state(rvf.camera, rvf.camera_tick, &mode) && mode == 2;
    int ports = stock_ports();
    return active ? ports : 0;
}

static int rvf_wait_resume(const struct identity *id, unsigned long long deadline)
{
    while (!stopping && monotime() < rvf_recovery_limit(deadline)) {
        if (!rvf_resume_owner(id)) return -1;
        check_peer();
        if (outside_peer || peer_check_error) return 0;
        int ports = rvf_resume_ports();
        if (ports & 2) return ports;
        if (callback_poll(NULL, 0, 150) < 0 && errno != EINTR) return 0;
    }
    return 0;
}

static int rvf_retry_stream(const char *reason)
{
    return !strcmp(reason, "STOCK_STREAM_ENDED") || !strcmp(reason, "STOCK_STREAM_UNAVAILABLE") ||
        !strcmp(reason, "STOCK_STREAM_HTTP_TEMPORARY") || !strcmp(reason, "STOCK_RVF_STATE_INTERRUPTED") ||
        !strcmp(reason, "STOCK_JPEG_TIMEOUT") || !strcmp(reason, "STOCK_HEARTBEAT_FAILED") ||
        !strcmp(reason, "STOCK_AVI_ALIGNMENT_TIMEOUT") || !strcmp(reason, "STOCK_AVI_ALIGNMENT_LIMIT") ||
        (remote_shot_active() && (!strcmp(reason, "STOCK_AVI_CHUNK_INVALID") ||
         !strcmp(reason, "STOCK_AVI_CHUNK_UNSUPPORTED") || !strcmp(reason, "STOCK_JPEG_INVALID")));
}

static const char *rvf_stream_session(struct rvf_url *stream, const struct rvf_url *control,
        const struct identity *id, unsigned char *buffer)
{
    unsigned long long deadline = 0, next_heartbeat = 0;
    for (;;) {
        if (deadline) {
            /* Keep this registered session. Never replay a control command. */
            callback_poll(NULL, 0, 250);
            int ports = rvf_wait_resume(id, deadline);
            if (ports <= 0) {
                if (stopping) return "STOCK_RVF_STOP_REQUESTED";
                if (outside_peer || peer_check_error) return "STOCK_PEER_OR_TABLE_CHANGED";
                return ports < 0 ? "STOCK_RVF_OWNER_OR_LINK_CHANGED" :
                    "STOCK_STREAM_RECOVERY_TIMEOUT";
            }
            unsigned long long until = rvf_recovery_limit(deadline);
            unsigned long long now = monotime();
            if (now >= until) continue;
            if (now >= next_heartbeat) {
                unsigned long long beat_limit = now + 1300;
                if (beat_limit > until) beat_limit = until;
                int beat = rvf_soap_local(control, id, buffer, 1, beat_limit);
                if (beat == 401 || beat == 403) return "STOCK_HEARTBEAT_DENIED";
                next_heartbeat = monotime() + 1500;
            }
            if (!(ports & 4)) {
                continue;
            }
            /* The native shutter response waits for its own encoder start. */
            if (remote_shutter_pending()) {
                continue;
            }
            now = monotime();
            if (now >= until) continue;
            unsigned long long request_limit = now + 2100;
            if (request_limit > until) request_limit = until;
            int status = rvf_soap_local(control, id, buffer, 0, request_limit);
            if (status == 200) {
                if (!rvf_xml_unescape((char *)buffer) || !rvf_stream_url(buffer, stream))
                    return "STOCK_STREAM_URL_UNVERIFIED";
            } else if (status == 401 || status == 403) {
                return "STOCK_INFORMATION_DENIED";
            } else if (status && status != 408 && status != 429 && status < 500) {
                return "STOCK_INFORMATION_UNAVAILABLE";
            }
            /* A busy control listener can still leave the last verified
             * media URL usable on the same registered camera session. */
            if (monotime() >= rvf_recovery_limit(deadline)) continue;
        }

        unsigned long long frames_before = rvf.frames;
        const char *reason = rvf_consume(stream, control, id, buffer, deadline);
        if (stopping || !rvf.frames || !rvf_retry_stream(reason)) return reason;
        if (deadline && rvf.frames == frames_before) continue;

        deadline = monotime() + RVF_STREAM_RECOVERY_MS;
        next_heartbeat = 0;
        if (remote) __atomic_store_n(&remote->recovering, 1, __ATOMIC_RELEASE);
        rvf.state = RVF_STARTING;
        if (!rvf_publish("STOCK_RVF_RECONNECTING")) return "RVF_JOURNAL_FAILED";
    }
}
