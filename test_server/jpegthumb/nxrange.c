/* nxrange.c — O(1) 64-bit byte-range streamer for download-cgi.
 *
 * Reads <length> bytes starting at 64-bit offset <start> from stdin (fd 0)
 * and writes them to stdout (fd 1) using ARM EABI _llseek(140) + 64 KiB buffer.
 * Replaces `tail -c +N | head -c L` which caused O(N^2) SD reads on chunked
 * video downloads and overflowed 32-bit ash arithmetic above 2 GiB.
 *
 * Build: ARM EABI, -O2 -nostdlib -static -fno-builtin -marm -mfloat-abi=soft.
 */
#include <asm/unistd.h>

#define BUF_SIZE 65536u
#define SEEK_SET 0
#define EINTR_NEG -4

static unsigned char buf[BUF_SIZE];

static int sc3(int n, int a, int b, int c)
{
    register int r0 __asm__("r0") = a;
    register int r1 __asm__("r1") = b;
    register int r2 __asm__("r2") = c;
    register int r7 __asm__("r7") = n;
    __asm__ volatile("svc 0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory", "cc");
    return r0;
}

static int sc5(int n, int a, int b, int c, int d, int e)
{
    register int r0 __asm__("r0") = a;
    register int r1 __asm__("r1") = b;
    register int r2 __asm__("r2") = c;
    register int r3 __asm__("r3") = d;
    register int r4 __asm__("r4") = e;
    register int r7 __asm__("r7") = n;
    __asm__ volatile("svc 0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r7) : "memory", "cc");
    return r0;
}

static int parse_u64(const char *s, unsigned long long *out)
{
    unsigned long long v = 0;
    if (!s || !*s) return -1;
    while (*s) {
        char c = *s++;
        unsigned d;
        if (c < '0' || c > '9') return -1;
        d = (unsigned)(c - '0');
        if (v > (0xFFFFFFFFFFFFFFFFULL - d) / 10ULL) return -1;
        v = v * 10ULL + d;
    }
    *out = v;
    return 0;
}

static int write_all(int fd, const unsigned char *p, unsigned len)
{
    while (len > 0) {
        int n = sc3(__NR_write, fd, (int)p, (int)len);
        if (n == EINTR_NEG) continue;
        if (n <= 0) return -1;
        p += (unsigned)n;
        len -= (unsigned)n;
    }
    return 0;
}

int nx_main(unsigned *sp)
{
    unsigned argc = sp[0];
    char **argv = (char **)(sp + 1);
    unsigned long long start = 0, rem = 0, pos = 0;

    if (argc != 3) return 2;
    if (parse_u64(argv[1], &start) < 0 || parse_u64(argv[2], &rem) < 0) return 2;

    if (start > 0) {
        int rc = sc5(__NR__llseek, 0,
                     (int)(unsigned)(start >> 32),
                     (int)(unsigned)(start & 0xFFFFFFFFu),
                     (int)&pos, SEEK_SET);
        if (rc < 0 || pos != start) return 3;
    }

    while (rem > 0) {
        unsigned want = rem > BUF_SIZE ? BUF_SIZE : (unsigned)rem;
        int n = sc3(__NR_read, 0, (int)buf, (int)want);
        if (n == EINTR_NEG) continue;
        if (n <= 0) return n == 0 ? 0 : 4;
        if (write_all(1, buf, (unsigned)n) < 0) return 5;
        rem -= (unsigned)n;
    }
    return 0;
}

__asm__(".global _start\n"
        "_start:\n"
        "mov r0, sp\n"
        "bl nx_main\n"
        "mov r7, #1\n"
        "svc 0\n");
