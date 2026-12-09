/* xshot —— 把相机 X 屏幕抓成 P6 PPM，拉回本机看。
 *
 * 用途（RVF 桥接契约 §6 第 1、3 项）：注入前后各抓一张，用肉眼/像素比较判断
 * 原厂菜单到底有没有被唤起、MOBILE 页停在哪一行。比推断 RVF 状态可靠。
 *
 * 只读：XGetImage 不改任何状态。编译见 tools/build-xprobes.sh。
 */
#define _POSIX_C_SOURCE 200809L

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>

static int mask_shift(unsigned long m)
{
    int s = 0;
    if (!m) return 0;
    while (!(m & 1u)) { m >>= 1; s++; }
    return s;
}

static unsigned char chan(unsigned long v, unsigned long m)
{
    unsigned long s, c, max;
    if (!m) return 0;
    s = (unsigned long)mask_shift(m);
    c = (v & m) >> s;
    max = m >> s;
    return max ? (unsigned char)((c * 255u) / max) : 0;
}

int main(int argc, char **argv)
{
    const char *out = argc >= 2 ? argv[1] : "/tmp/nxshot.ppm";
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) { fprintf(stderr, "xshot: XOpenDisplay failed\n"); return 1; }

    int s = DefaultScreen(dpy);
    Window root = RootWindow(dpy, s);
    int w = DisplayWidth(dpy, s), h = DisplayHeight(dpy, s);
    XImage *img = XGetImage(dpy, root, 0, 0, (unsigned)w, (unsigned)h, AllPlanes, ZPixmap);
    if (!img) { fprintf(stderr, "xshot: XGetImage failed\n"); XCloseDisplay(dpy); return 1; }

    FILE *f = fopen(out, "wb");
    if (!f) { fprintf(stderr, "xshot: cannot write %s\n", out); XDestroyImage(img); XCloseDisplay(dpy); return 1; }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            unsigned long p = XGetPixel(img, x, y);
            unsigned char rgb[3];
            if (img->depth >= 24) {
                rgb[0] = (unsigned char)((p >> 16) & 0xff);
                rgb[1] = (unsigned char)((p >> 8) & 0xff);
                rgb[2] = (unsigned char)(p & 0xff);
            } else {
                /* 低色深：按掩码换算到 8bit，够看内容即可。 */
                rgb[0] = chan(p, img->red_mask);
                rgb[1] = chan(p, img->green_mask);
                rgb[2] = chan(p, img->blue_mask);
            }
            fwrite(rgb, 1, 3, f);
        }
    }
    fclose(f);
    fprintf(stderr, "xshot: %dx%d depth=%d -> %s\n", w, h, img->depth, out);
    XDestroyImage(img);
    XCloseDisplay(dpy);
    return 0;
}
