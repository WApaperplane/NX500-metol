/* SPDX-License-Identifier: AGPL-3.0-only */

/* NX500 keep-alive key used by nx-remote-controller-mod. Send only to the
 * original camera window, leaving focus and the physical key lease alone. */
static void wifi_rvf_keepalive(unsigned long now) {
    static unsigned long next;
    if (!wifi_is_rvf() || !wifi_native_ready || !wifi_qr_valid || wifi_native_popup ||
        wifi_close_requested || wifi_native_released) {
        next = 0;
        return;
    }
    if (next && (long)(now - next) < 0) return;
    next = now + 8000;
    struct nxl_rvf_ui_request request;
    uint32_t gui, mode;
    if (!nxl_rvf_ui_read(&request) || request.command != NXL_RVF_UI_OPEN || request.window != previous ||
        !nxl_rvf_ui_observe(request.camera, request.camera_tick, &gui, &mode) ||
        gui != NXL_RVF_GUI_VIEWFINDER || mode != 2) return;
    XWindowAttributes window;
    if (!XGetWindowAttributes(dpy, previous, &window) || window.map_state != IsViewable) return;
    KeyCode key = XKeysymToKeycode(dpy, 0x1008ff13u);  /* XF86AudioRaiseVolume */
    if (!key) return;
    XEvent event = {0};
    event.xkey = (XKeyEvent){.type=KeyPress, .display=dpy, .window=previous,
        .root=window.root, .time=CurrentTime, .keycode=key, .same_screen=True};
    if (!XSendEvent(dpy, previous, True, KeyPressMask, &event)) return;
    event.xkey.type = KeyRelease;
    XSendEvent(dpy, previous, True, KeyPressMask, &event);
    XFlush(dpy);
}

/* The input listener handles native MOBILE and viewfinder. Forward MENU
 * for an owned exit during the popup or SmartLink stages too. */
static void wifi_rvf_cancel_popup(unsigned long now) {
    static uint64_t issued, owner_tick;
    static pid_t owner;
    static unsigned long next;
    static unsigned attempts;
    if (!wifi_is_rvf()) return;
    struct nxl_rvf_ui_request request;
    if (!nxl_rvf_ui_read(&request) || request.command != NXL_RVF_UI_EXIT ||
        request.window != previous) return;
    if (request.issued != issued || request.owner != owner || request.owner_tick != owner_tick) {
        issued = request.issued;
        owner = request.owner;
        owner_tick = request.owner_tick;
        next = attempts = 0;
    }
    if (attempts >= 3 || (next && (long)(now - next) < 0)) return;
    uint32_t gui, mode;
    if (!nxl_rvf_ui_observe(request.camera, request.camera_tick, &gui, &mode)) return;
    int screen = nxl_rvf_exit_screen(gui, mode, wifi_native_popup || !wifi_native_ready);
    if (screen != 2 && screen != 3) return;
    attempts++;
    next = now + 1000;
    wifi_native_focus(1);
    wifi_relay_native_key(135);  /* Original camera MENU. */
}
