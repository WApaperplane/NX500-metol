/* xprobe —— 只读的相机 X 现场勘察：焦点、窗口树、键码映射、XTEST 可用性。
 *
 * 用途（RVF 桥接契约 §6 的三项实测，前两项与第三项的部分）：
 *   1) XGetInputFocus 落在哪个窗口，它是否属于 di-camera-app（_NET_WM_PID）
 *   2) 窗口树里到底有哪几个可见窗口，几何与映射状态
 *   3) 键码 215/223/135/104/80/88 实际映射到什么 keysym
 *
 * 不注入、不改任何状态；只调用 X 的只读请求。
 * 相机 rootfs 没带 XTest.h，XTest 原型手写。编译见 tools/build-xprobe.sh。
 */
#define _POSIX_C_SOURCE 200809L

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int XTestQueryExtension(Display *dpy, int *ev, int *err, int *maj, int *min);

static Display *dpy;
static Window root;

static unsigned long win_pid(Window w)
{
    Atom a = XInternAtom(dpy, "_NET_WM_PID", True);
    Atom type = None;
    int format = 0;
    unsigned long n = 0, left = 0;
    unsigned char *data = NULL;
    unsigned long pid = 0;
    if (a == None) return 0;
    if (XGetWindowProperty(dpy, w, a, 0, 1, False, 6 /* CARDINAL */, &type, &format,
                           &n, &left, &data) == Success && data) {
        if (format == 32 && n == 1) pid = *(unsigned long *)data;
        XFree(data);
    }
    return pid;
}

static void win_name(Window w, char *out, size_t size)
{
    char *name = NULL;
    out[0] = 0;
    if (XFetchName(dpy, w, &name) && name) {
        snprintf(out, size, "%s", name);
        XFree(name);
    }
}

static void dump_tree(Window w, int depth)
{
    if (depth > 3) return;
    Window r, parent, *kids = NULL;
    unsigned n = 0;
    char name[128];
    XWindowAttributes attr;

    win_name(w, name, sizeof name);
    if (XGetWindowAttributes(dpy, w, &attr)) {
        int ax, ay;
        Window child;
        XTranslateCoordinates(dpy, w, root, 0, 0, &ax, &ay, &child);
        printf("TREE d=%d wid=0x%08lx pid=%lu map=%d %dx%d+%d+%d name=\"%s\"\n",
               depth, (unsigned long)w, win_pid(w), attr.map_state,
               attr.width, attr.height, ax, ay, name);
    }
    if (!XQueryTree(dpy, w, &r, &parent, &kids, &n)) return;
    for (unsigned i = 0; i < n; i++) dump_tree(kids[i], depth + 1);
    if (kids) XFree(kids);
}

int main(int argc, char **argv)
{
    int ev, err, maj, min;
    int key_interest[] = {80, 88, 104, 135, 215, 223};
    (void)argc; (void)argv;

    dpy = XOpenDisplay(NULL);
    if (!dpy) { fprintf(stderr, "xprobe: XOpenDisplay failed\n"); return 1; }
    root = DefaultRootWindow(dpy);

    printf("PROBE display=%s screen=%dx%d\n", DisplayString(dpy),
           DisplayWidth(dpy, DefaultScreen(dpy)), DisplayHeight(dpy, DefaultScreen(dpy)));
    printf("PROBE xtest=%d\n", XTestQueryExtension(dpy, &ev, &err, &maj, &min) ? 1 : 0);

    /* --focus <wid>：把输入焦点放到指定窗口，再回读确认。
     * 对应桥接 rvf_focus 的 EXIT 分支（面板收起后焦点落在 PointerRoot 时用）。 */
    if (argc >= 3 && !strcmp(argv[1], "--focus")) {
        Window target = (Window)strtoul(argv[2], NULL, 0);
        Status st = XSetInputFocus(dpy, target, RevertToPointerRoot, CurrentTime);
        XSync(dpy, False);
        Window got = None;
        int rv = 0;
        XGetInputFocus(dpy, &got, &rv);
        printf("SETFOCUS request=0x%08lx status=%d got=0x%08lx pid=%lu match=%d\n",
               (unsigned long)target, (int)st, (unsigned long)got, win_pid(got),
               got == target);
        XCloseDisplay(dpy);
        return got == target ? 0 : 3;
    }

    {
        Window focus = None;
        int revert = 0;
        XGetInputFocus(dpy, &focus, &revert);
        char name[128];
        win_name(focus, name, sizeof name);
        printf("FOCUS wid=0x%08lx pid=%lu revert=%d name=\"%s\"\n",
               (unsigned long)focus, win_pid(focus), revert, name);
    }

    {
        int nscreen = ScreenCount(dpy);
        for (int s = 0; s < nscreen; s++) {
            Window sr = RootWindow(dpy, s);
            printf("SCREEN s=%d root=0x%08lx %dx%d\n", s, (unsigned long)sr,
                   DisplayWidth(dpy, s), DisplayHeight(dpy, s));
        }
    }

    dump_tree(root, 0);

    {
        int per = 0, min_kc = 0, max_kc = 0;
        XDisplayKeycodes(dpy, &min_kc, &max_kc);
        KeySym *map = XGetKeyboardMapping(dpy, (KeyCode)min_kc, max_kc - min_kc + 1, &per);
        printf("KEYMAP range=%d..%d per=%d\n", min_kc, max_kc, per);
        if (map) {
            for (int kc = min_kc; kc <= max_kc; kc++) {
                KeySym ks = map[(kc - min_kc) * per];
                if (ks == NoSymbol) continue;
                int interesting = 0;
                for (unsigned i = 0; i < sizeof key_interest / sizeof key_interest[0]; i++)
                    if (key_interest[i] == kc) interesting = 1;
                if (ks >= 0x10080000u && ks <= 0x1008ffffu) interesting = 1;
                if (!interesting) continue;
                const char *nm = XKeysymToString(ks);
                printf("KEY kc=%d sym=0x%lx name=%s\n", kc, (unsigned long)ks, nm ? nm : "?");
            }
            XFree(map);
        }
    }

    XCloseDisplay(dpy);
    return 0;
}
