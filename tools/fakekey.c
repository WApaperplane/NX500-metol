/* fakekey —— 用 XTEST 在相机 X server 上合成一次「按下 + 抬起」某个键码。
 *
 * 用途（RVF 桥接契约 §6 第 1、3 项）：
 *   1) 不持有 XGrabKey 时，注入 keycode 223 能否唤起原厂 Wi-Fi/MOBILE 菜单
 *   3) keycode 135(=MENU) / 104(=OK) 是否真的对应原厂菜单语义
 *
 * 一次只发一个键码，按住时长可调；不连发序列，避免把原厂菜单点乱。
 * 编译见 tools/build-fakekey.sh。
 */
#define _POSIX_C_SOURCE 200809L

#include <X11/Xlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static void delay_ms(int ms)
{
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

extern int XTestQueryExtension(Display *dpy, int *ev, int *err, int *maj, int *min);
extern int XTestFakeKeyEvent(Display *dpy, unsigned int keycode, int is_press, unsigned long delay);

static void print_focus(Display *dpy, const char *tag)
{
    Window focus = None;
    int revert = 0;
    XGetInputFocus(dpy, &focus, &revert);
    fprintf(stderr, "fakekey: %s focus=0x%08lx revert=%d\n", tag, (unsigned long)focus, revert);
}

int main(int argc, char **argv)
{
    Display *dpy;
    int keycode = 223, hold_ms = 80, n = 1, i;

    if (argc >= 2) keycode = atoi(argv[1]);
    if (argc >= 3) hold_ms = atoi(argv[2]);
    if (argc >= 4) n = atoi(argv[3]);
    if (keycode < 8 || keycode > 255) {
        fprintf(stderr, "fakekey: keycode out of range (8..255)\n");
        return 2;
    }

    dpy = XOpenDisplay(NULL);
    if (!dpy) { fprintf(stderr, "fakekey: XOpenDisplay failed\n"); return 1; }
    {
        int ev, err, maj, min;
        if (!XTestQueryExtension(dpy, &ev, &err, &maj, &min)) {
            fprintf(stderr, "fakekey: XTEST not available\n");
            return 2;
        }
    }

    print_focus(dpy, "before");
    for (i = 0; i < n; i++) {
        XTestFakeKeyEvent(dpy, (unsigned)keycode, True, 0);
        XSync(dpy, False);
        delay_ms(hold_ms);
        XTestFakeKeyEvent(dpy, (unsigned)keycode, False, 0);
        XSync(dpy, False);
        if (i + 1 < n) delay_ms(300);
    }
    delay_ms(200);
    print_focus(dpy, "after");
    fprintf(stderr, "fakekey: sent keycode=%d hold=%dms n=%d\n", keycode, hold_ms, n);
    XCloseDisplay(dpy);
    return 0;
}
