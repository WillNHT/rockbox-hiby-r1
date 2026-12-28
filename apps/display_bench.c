/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This software is distributed on an "AS IS" basis, WITHOUT WARRANTY OF ANY
 * KIND, either express or implied.
 *
 ****************************************************************************/

/* The display benchmark.
 *
 * Rendering work on this player has been planned on guesses about the
 * panel, the framebuffer driver and the CPU, and the guesses were checked
 * by looking at the device after the code was written. This measures them
 * first. Three runs, each a text file of its own in /display_bench:
 *
 *   measure  no hands needed: driver, refresh, memory, pixel kernels, the
 *            engine as it is, scheduling, and whether the two framebuffer
 *            planes really hold what the engine meant them to
 *   eyes     patterns a person has to judge, and the touch panel
 *   trace    every present during a minute of ordinary use
 *
 * A section's name is on the card before the section starts, so if the
 * player hangs the last line of the file says what did it. What can hang,
 * or change the video mode, comes last. Nothing is allocated: the working
 * buffers are the plugin buffer's.
 *
 * What needs the framebuffer device is left out of the simulator, which
 * has none (HAVE_LCD_PRESENT_STATS). The rest runs there too, and the
 * [scene] sums of a simulator and a device build of the same commit have
 * to be equal: that is what makes a simulator screenshot evidence. */

#include "config.h"

#ifdef HAVE_LCD_LAYERS

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "system.h"
#include "kernel.h"
#include "file.h"
#include "dir.h"
#include "general.h"
#include "lcd.h"
#include "lcd-layers.h"
#include "lcd-transition.h"
#include "font.h"
#include "button.h"
#include "backlight.h"
#include "powermgmt.h"
#include "audio.h"
#include "settings.h"
#include "list.h"
#include "splash.h"
#include "plugin.h"
#include "version.h"
#include "crc32.h"
#include "canvas.h"
#include "display_bench.h"

#ifdef HAVE_LCD_PRESENT_STATS
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/fb.h>
#include <linux/input.h>
#include "lcd-target.h"
#include "backlight-target.h"
#ifndef FBIO_WAITFORVSYNC
#define FBIO_WAITFORVSYNC _IOW('F', 0x20, uint32_t)
#endif
#ifndef input_event_sec         /* kernel headers before 4.16 */
#define input_event_sec  time.tv_sec
#define input_event_usec time.tv_usec
#endif
#endif

#define W    LCD_WIDTH
#define H    LCD_HEIGHT
#define NPIX (W * H)

#define BENCH_DIR   "/display_bench"
#define BENCH_Z     2000        /* over any skin, under the screenshot's */
#define MAX_SAMPLES 4096

extern struct frame_buffer_t lcd_framebuffer_default;
#define FB lcd_framebuffer_default.fb_ptr

/* The plugin buffer, cut up. */
static fb_data *buf_a, *buf_b;          /* a frame each */
static unsigned char *buf_cov;          /* a frame of coverage */
static uint32_t *us;                    /* the samples being taken */

static bool stop;                       /* POWER was pressed */
static char report[MAX_PATH];
static int out = -1;

/* --- the report --------------------------------------------------------- */

static void put(const char *fmt, ...) ATTRIBUTE_PRINTF(1, 2);
static void put(const char *fmt, ...)
{
    char line[256];
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n > 0 && out >= 0)
        write(out, line, MIN(n, (int)sizeof(line) - 1));
}

static bool report_open(const char *kind)
{
    mkdir(BENCH_DIR);
    if (!create_numbered_filename(report, BENCH_DIR, kind, ".txt", 2
                                  IF_CNFN_NUM_(, NULL)))
        return false;
    out = creat(report, 0666);
    if (out < 0)
        return false;
    put("rockbox display benchmark, format 1\nversion %s\n", rbversion);
#ifdef SIMULATOR
    put("SIMULATOR: only [scene] means anything here\n");
#endif
    return true;
}

static void report_close(void)
{
    if (out < 0)
        return;
    put("\n%s\n", stop ? "STOPPED" : "END");
    fsync(out);
    close(out);
    out = -1;
}

/* Everything below that is not the report is the OS's, not Rockbox's. */
#ifdef HAVE_LCD_PRESENT_STATS
#undef open
#undef read
#undef close
#undef opendir
#undef readdir
#undef closedir
#endif

/* --- time and samples --------------------------------------------------- */

static uint64_t ns_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + ts.tv_nsec;
}

/* Wraps after 71 minutes; only differences are used. */
static uint32_t us_now(void)
{
    return (uint32_t)(ns_now() / 1000);
}

static void spin_us(uint32_t n)
{
    uint32_t t = us_now();
    while (us_now() - t < n)
        ;
}

static void nap_us(long n)
{
    struct timespec ts = { n / 1000000, (n % 1000000) * 1000 };
    nanosleep(&ts, NULL);
}

/* A cable or a shutdown that came during a run, for the menu to deal with
 * once the report is closed. */
static long held_event;
static intptr_t held_data;

static void check_buttons(void)
{
    long b;
    while ((b = button_get(false)) != BUTTON_NONE)
    {
        if (b == BUTTON_POWER)
            stop = true;
        else if (b == SYS_USB_CONNECTED || b == SYS_POWEROFF || b == SYS_REBOOT)
        {
            held_event = b;
            held_data = button_get_data();
            stop = true;
        }
    }
}

/* Between measurements: let the codec catch up, keep the player awake and
 * see whether the user wants out. */
static void rest(void)
{
    sleep(HZ / 10);
    reset_poweroff_timer();
    check_buttons();
}

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

/* n of us[], sorted in place. The median comes back. */
static uint32_t dist(const char *name, int n)
{
    uint64_t sum = 0;
    int i;

    if (n <= 0)
    {
        put("%s: no samples\n", name);
        return 0;
    }
    qsort(us, n, sizeof(*us), cmp_u32);
    for (i = 0; i < n; i++)
        sum += us[i];
    put("%s: us min %lu p50 %lu p95 %lu p99 %lu max %lu avg %lu n %d\n", name,
        (unsigned long)us[0], (unsigned long)us[n / 2],
        (unsigned long)us[n * 95 / 100], (unsigned long)us[n * 99 / 100],
        (unsigned long)us[n - 1], (unsigned long)(sum / n), n);
    return us[n / 2];
}

/* --- drawing ------------------------------------------------------------ */

#define BAR_W    40             /* the bar the eye tests move, and how far */
#define BAR_STEP 8              /* it goes at each refresh */

static void fb_fill(int x, int y, int w, int h, fb_data c)
{
    for (; h > 0; h--, y++)
        for (int i = 0; i < w; i++)
            FB[(size_t)y * W + x + i] = c;
}

static struct canvas_surface fb_canvas(void)
{
    struct canvas_surface s;
    canvas_surface_init(&s, FB, NULL, W, H, W);
    return s;
}

/* Something with an edge in every direction to look at and copy. */
static void fb_picture(void)
{
    struct canvas_surface s = fb_canvas();
    struct canvas_rect r = { 0, 0, W, H };
    canvas_gradient(&s, &r, CANVAS_RGB(16, 32, 64), CANVAS_RGB(96, 48, 80),
                    true, true);
    for (int y = 0; y < H; y += 80)
        fb_fill(0, y, W, 2, LCD_WHITE);
    for (int x = 0; x < W; x += 80)
        fb_fill(x, 0, 2, H, LCD_WHITE);
}

/* False once the user has had enough. */
static bool section(const char *name)
{
    rest();
    if (stop)
        return false;
    put("\n[%s]\n", name);
    fsync(out);
    fb_picture();
    splashf(0, "Measuring: %s", name);
    return true;
}

/* How a run of pixels is covered: none of it, like a glyph, half
 * transparent all over, all of it. */
enum { P_CLEAR, P_GLYPH, P_HALF, P_SOLID, P_COUNT };
static const char * const pattern_name[P_COUNT] =
    { "clear", "glyph", "half", "solid" };

static unsigned char cover(int pattern, int i)
{
    static const unsigned char glyph[12] =
        { 0, 0, 0, 0, 0, 0, 0, 0, 96, 255, 255, 160 };
    switch (pattern)
    {
    case P_CLEAR: return 0;
    case P_GLYPH: return glyph[i % 12];
    case P_HALF:  return 128;
    default:      return 255;
    }
}

static void surface_fill(struct lcd_surface *s, int pattern, fb_data c)
{
    for (int y = s->y; y < s->y + s->h; y++)
    {
        fb_data *p = s->fb.fb_ptr + (size_t)y * W + s->x;
        unsigned char *cov = lcd_surface_coverage(p);
        for (int x = 0; x < s->w; x++)
        {
            cov[x] = cover(pattern, x + y);
            p[x] = cov[x] ? c : LCD_LAYER_KEY;
        }
    }
}

/* The picture as the engine means it: framebuffer, surfaces, layers. */
static void compose_into(fb_data *dst)
{
    memcpy(dst, FB, NPIX * sizeof(fb_data));
    lcd_layers_blend(dst, W, 0, 0, W, H);
}

/* --- [env] -------------------------------------------------------------- */

#ifdef HAVE_LCD_PRESENT_STATS
/* The first lines of a text file, each with a name in front. */
static void put_file(const char *name, const char *path, int lines)
{
    char line[200];
    FILE *f = fopen(path, "r");

    if (!f)
        return;
    while (lines-- > 0 && fgets(line, sizeof(line), f))
    {
        line[strcspn(line, "\n")] = '\0';
        put("%s: %s\n", name, line);
    }
    fclose(f);
}

/* Names only: a vendor's attribute can do things when it is read. */
static void put_dir(const char *path)
{
    DIR *d = opendir(path);
    struct dirent *e;
    int col = 0;

    if (!d)
        return;
    put("ls %s:", path);
    while ((e = readdir(d)))
    {
        if (e->d_name[0] == '.' || !strncmp(e->d_name, "tty", 3) ||
            !strncmp(e->d_name, "ram", 3) || !strncmp(e->d_name, "loop", 4) ||
            !strncmp(e->d_name, "pty", 3))
            continue;
        if (++col % 12 == 0)
            put("\n ");
        put(" %s", e->d_name);
    }
    put("\n");
    closedir(d);
}

/* Who else is using the one core, over a second. */
static void put_busy(void)
{
    static struct { int pid; unsigned long t; } seen[160];
    int n = 0;

    for (int pass = 0; pass < 2; pass++)
    {
        DIR *d = opendir("/proc");
        struct dirent *e;

        if (!d)
            return;
        while ((e = readdir(d)))
        {
            char path[32], line[256], *p, *name;
            unsigned long u, s;
            int pid = atoi(e->d_name), i;
            FILE *f;

            if (pid <= 0)
                continue;
            snprintf(path, sizeof(path), "/proc/%d/stat", pid);
            f = fopen(path, "r");
            if (!f)
                continue;
            p = fgets(line, sizeof(line), f);
            fclose(f);
            if (!p || !(name = strchr(line, '(')) || !(p = strrchr(line, ')')))
                continue;
            *p = '\0';
            if (sscanf(p + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u"
                              " %lu %lu", &u, &s) != 2)
                continue;
            if (pass == 0)
            {
                if (n < (int)ARRAYLEN(seen))
                {
                    seen[n].pid = pid;
                    seen[n++].t = u + s;
                }
                continue;
            }
            for (i = 0; i < n && seen[i].pid != pid; i++)
                ;
            if (i < n && u + s > seen[i].t)
                put("busy: %s %lu ticks in 1 s\n", name + 1,
                    u + s - seen[i].t);
        }
        closedir(d);
        if (pass == 0)
            sleep(HZ);
    }
}

static void put_cmdline(void)
{
    /* Only what says how memory is cut up: the rest can name the owner. */
    char line[1024], *p;
    FILE *f = fopen("/proc/cmdline", "r");

    if (!f)
        return;
    if (fgets(line, sizeof(line), f))
        for (p = strtok(line, " \n"); p; p = strtok(NULL, " \n"))
            if (!strncmp(p, "mem", 3) || !strncmp(p, "rmem", 4) ||
                !strncmp(p, "nmem", 4) || !strncmp(p, "cma", 3))
                put("cmdline: %s\n", p);
    fclose(f);
}
#endif /* HAVE_LCD_PRESENT_STATS */

static void sec_env(void)
{
    struct timespec ts;

    put("target %s, %dx%d, %d bpp, HZ %d\n", MODEL_NAME, W, H, LCD_DEPTH, HZ);
    put("wps %s, sbs %s, font %s\n", global_settings.wps_file,
        global_settings.sbs_file, global_settings.font_file);
    put("audio %s\n", audio_status() & AUDIO_STATUS_PAUSE ? "paused" :
                      audio_status() & AUDIO_STATUS_PLAY ? "playing" :
                      "stopped");
    clock_getres(CLOCK_MONOTONIC, &ts);
    put("clock resolution %ld ns\n", (long)ts.tv_nsec);
#ifdef HAVE_LCD_PRESENT_STATS
    {
        static const char * const attr[] = { "name", "modes", "mode",
            "virtual_size", "stride", "bits_per_pixel", "rotate", "pan" };
        char path[64], name[24];

        put_file("kernel", "/proc/version", 1);
        put_file("cpu", "/proc/cpuinfo", 24);
        put_file("mem", "/proc/meminfo", 6);
        put_file("load", "/proc/loadavg", 1);
        put_file("fb", "/proc/fb", 8);
        put_file("misc", "/proc/misc", 32);
        put_file("module", "/proc/modules", 40);
        put_cmdline();
        for (int fb = 0; fb < 8; fb++)
            for (unsigned i = 0; i < ARRAYLEN(attr); i++)
            {
                snprintf(path, sizeof(path), "/sys/class/graphics/fb%d/%s",
                         fb, attr[i]);
                snprintf(name, sizeof(name), "fb%d.%s", fb, attr[i]);
                put_file(name, path, 4);
            }
        put_file("governor",
                 "/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", 1);
        put_file("freq",
                 "/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", 1);
        put_file("backlight max",
                 "/sys/class/backlight/backlight_pwm0/max_brightness", 1);
        put_dir("/sys/class/graphics");
        put_dir("/sys/class/graphics/fb0");
        put_dir("/sys/class/graphics/fb0/device");
        put_dir("/dev");
        put_busy();
    }
#endif
}

/* --- [mem] -------------------------------------------------------------- */

enum { MEM_READ, MEM_WRITE, MEM_COPY };

static volatile uint32_t sink;

static uint32_t read_words(const void *src, size_t bytes)
{
    const uint32_t *p = src, *e = p + bytes / 4;
    uint32_t s = 0;
    for (; p < e; p += 8)
        s += p[0] ^ p[1] ^ p[2] ^ p[3] ^ p[4] ^ p[5] ^ p[6] ^ p[7];
    return s;
}

/* MB/s, the best of four goes of a couple of milliseconds. */
static unsigned long mem_rate(int op, void *dst, const void *src, size_t bytes)
{
    int reps = MAX(1, (int)(256 * 1024 / bytes));
    uint64_t best = ~0ull;

    for (int go = 0; go < 4; go++)
    {
        uint64_t t = ns_now();
        for (int i = 0; i < reps; i++)
        {
            if (op == MEM_READ)
                sink += read_words(src, bytes);
            else if (op == MEM_WRITE)
                memset(dst, i, bytes);
            else
                memcpy(dst, src, bytes);
        }
        t = ns_now() - t;
        best = MIN(best, t);
    }
    return (unsigned long)((uint64_t)bytes * reps * 1000 / MAX(best, 1));
}

#ifdef HAVE_LCD_PRESENT_STATS
static fb_data *back_plane(void);
#endif

static void sec_mem(void)
{
    static const size_t size[] =
        { 4096, 8192, 16384, 32768, 65536, 131072, 262144, NPIX * 2 };

    for (unsigned i = 0; i < ARRAYLEN(size); i++)
        put("ram %lu KiB: read %lu write %lu copy %lu MB/s\n",
            (unsigned long)size[i] / 1024,
            mem_rate(MEM_READ, NULL, buf_a, size[i]),
            mem_rate(MEM_WRITE, buf_b, NULL, size[i]),
            mem_rate(MEM_COPY, buf_b, buf_a, size[i]));
#ifdef HAVE_LCD_PRESENT_STATS
    {
        fb_data *back = back_plane();
        unsigned long t;

        put("fb plane: read %lu write %lu MB/s\n",
            mem_rate(MEM_READ, NULL, back, NPIX * 2),
            mem_rate(MEM_WRITE, back, NULL, NPIX * 2));
        put("fb plane: from ram %lu to ram %lu plane to plane %lu MB/s\n",
            mem_rate(MEM_COPY, back, buf_a, NPIX * 2),
            mem_rate(MEM_COPY, buf_b, back, NPIX * 2),
            mem_rate(MEM_COPY, back, back == framebuffer ?
                     framebuffer + NPIX : framebuffer, NPIX * 2));
        /* A page is zeroed the first time it is written: what the first
         * frame that uses a new buffer pays on top. */
        for (int i = 0; i < 4; i++)
        {
            void *p = mmap(NULL, NPIX * 2, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (p == MAP_FAILED)
                break;
            t = us_now();
            for (size_t o = 0; o < NPIX * 2; o += 4096)
                ((volatile char *)p)[o] = 1;
            us[i] = us_now() - t;
            munmap(p, NPIX * 2);
            if (i == 3)
                dist("first touch of a new frame", 4);
        }
    }
#endif
}

/* --- [px] --------------------------------------------------------------- */

/* One row each, the inner loops a compositor could be built from, so its
 * frame can be costed as pixels times nanoseconds before it is written. */
typedef uint32_t __attribute__((may_alias)) word;

static inline fb_data mix(fb_data dst, fb_data src, unsigned a)
{
    unsigned w = (a + (a >> 7)) >> 3;           /* as lcd-layers.c */
    uint32_t d = (dst | ((uint32_t)dst << 16)) & 0x07e0f81f;
    uint32_t s = (src | ((uint32_t)src << 16)) & 0x07e0f81f;
    d = ((s * w + d * (32 - w)) >> 5) & 0x07e0f81f;
    return (fb_data)(d | (d >> 16));
}

static inline fb_data pack565(uint32_t p)
{
    return ((p >> 8) & 0xf800) | ((p >> 5) & 0x07e0) | ((p >> 3) & 0x001f);
}

/* premultiplied source over dst, four 8-bit channels */
static inline uint32_t over32(uint32_t d, uint32_t s)
{
    unsigned k = 256 - (s >> 24);
    return s + (((d & 0xff00ff) * k >> 8) & 0xff00ff) +
               ((((d >> 8) & 0xff00ff) * k) & 0xff00ff00);
}

typedef void px_fn(void *dst, const void *src, const unsigned char *a, int n);

static void px_copy(void *dst, const void *src, const unsigned char *a, int n)
{
    (void)a;
    memcpy(dst, src, n * sizeof(fb_data));
}

/* today's: a key colour and a coverage plane */
static void px_key(void *dst, const void *src, const unsigned char *a, int n)
{
    fb_data *d = dst;
    const fb_data *s = src;
    for (int i = 0; i < n; i++)
    {
        if (s[i] == LCD_LAYER_KEY)
            continue;
        d[i] = a[i] == 255 ? s[i] : mix(d[i], s[i], a[i]);
    }
}

/* RGB565 and an alpha plane, no key */
static void px_a8(void *dst, const void *src, const unsigned char *a, int n)
{
    fb_data *d = dst;
    const fb_data *s = src;
    for (int i = 0; i < n; i++)
    {
        if (!a[i])
            continue;
        d[i] = a[i] == 255 ? s[i] : mix(d[i], s[i], a[i]);
    }
}

/* the same, looking at four alphas at a time */
static void px_a8x4(void *dst, const void *src, const unsigned char *a, int n)
{
    fb_data *d = dst;
    const fb_data *s = src;
    for (; n >= 4; n -= 4, d += 4, s += 4, a += 4)
    {
        uint32_t v = *(const word *)a;
        if (!v)
            continue;
        if (v == 0xffffffff)
        {
            ((word *)d)[0] = ((const word *)s)[0];
            ((word *)d)[1] = ((const word *)s)[1];
            continue;
        }
        px_a8(d, s, a, 4);
    }
}

/* a whole layer at one opacity */
static void px_opacity(void *dst, const void *src, const unsigned char *a,
                       int n)
{
    fb_data *d = dst;
    const fb_data *s = src;
    (void)a;
    for (int i = 0; i < n; i++)
        d[i] = mix(d[i], s[i], 144);
}

/* a scrim: one colour at one opacity */
static void px_veil(void *dst, const void *src, const unsigned char *a, int n)
{
    fb_data *d = dst;
    (void)src; (void)a;
    for (int i = 0; i < n; i++)
        d[i] = mix(d[i], 0x18e3, 96);
}

/* premultiplied ARGB8888 straight onto RGB565 */
static void px_argb(void *dst, const void *src, const unsigned char *a, int n)
{
    fb_data *d = dst;
    const uint32_t *s = src;
    (void)a;
    for (int i = 0; i < n; i++)
    {
        unsigned k = 256 - (s[i] >> 24);
        if (k == 256)
            continue;
        d[i] = k == 1 ? pack565(s[i]) : pack565(s[i]) + mix(0, d[i], k - 1);
    }
}

/* premultiplied ARGB8888 onto a 32-bit frame */
static void px_argb32(void *dst, const void *src, const unsigned char *a, int n)
{
    uint32_t *d = dst;
    const uint32_t *s = src;
    (void)a;
    for (int i = 0; i < n; i++)
    {
        if (!(s[i] >> 24))
            continue;
        d[i] = s[i] >> 24 == 255 ? s[i] : over32(d[i], s[i]);
    }
}

/* what a 32-bit frame costs on its way to a 16-bit panel */
static void px_pack(void *dst, const void *src, const unsigned char *a, int n)
{
    fb_data *d = dst;
    const uint32_t *s = src;
    (void)a;
    for (int i = 0; i < n; i++)
        d[i] = pack565(s[i]);
}

static void px_packdither(void *dst, const void *src, const unsigned char *a,
                          int n)
{
    static const uint32_t t[4] = { 0x000000, 0x040204, 0x010001, 0x050305 };
    fb_data *d = dst;
    const uint32_t *s = src;
    (void)a;
    for (int i = 0; i < n; i++)
        d[i] = pack565((s[i] & 0xf8fcf8) + t[i & 3]);
}

static const struct
{
    const char *name;
    px_fn *fn;
    bool src32, dst32, by_pattern;
} kernel[] =
{
    { "copy",          px_copy,       false, false, false },
    { "key+coverage",  px_key,        false, false, true  },
    { "565+a8",        px_a8,         false, false, true  },
    { "565+a8 by 4",   px_a8x4,       false, false, true  },
    { "opacity",       px_opacity,    false, false, false },
    { "veil",          px_veil,       false, false, false },
    { "argb on 565",   px_argb,       true,  false, true  },
    { "argb on 32",    px_argb32,     true,  true,  true  },
    { "32 to 565",     px_pack,       true,  false, false },
    { "32 to 565 dith", px_packdither, true, false, false },
};

#define BAND 160                /* rows: 150 KiB at 16 bits, past the L2 */

/* Hundredths of a nanosecond a pixel, the best of four. dst_step 0 draws
 * every row onto one, which stays in the cache: composing a line at a
 * time. */
static unsigned long px_cost(int k, void *dst, int dst_step)
{
    int bpp = kernel[k].src32 ? 4 : 2;
    uint64_t best = ~0ull;

    for (int go = 0; go < 4; go++)
    {
        uint64_t t = ns_now();
        for (int y = 0; y < BAND; y++)
            kernel[k].fn((char *)dst + y * dst_step,
                         (char *)buf_a + y * W * bpp, buf_cov + y * W, W);
        t = ns_now() - t;
        best = MIN(best, t);
    }
    return (unsigned long)(best * 100 / (BAND * W));
}

static void px_source(int k, int pattern)
{
    for (int i = 0; i < BAND * W; i++)
    {
        unsigned a = cover(pattern, i % W + i / W);
        buf_cov[i] = a;
        if (kernel[k].src32)
            ((word *)buf_a)[i] = (a << 24) | (a * 3 / 4) << 16 |
                                 (a / 2) << 8 | a / 4;
        else
            buf_a[i] = a ? 0x5aa5 + (i & 7) : LCD_LAYER_KEY;
    }
}

static void sec_px(void)
{
    struct { const char *name; void *px; int step; } dst[] =
    {
        { "line",  buf_b, 0 },
        { "ram",   buf_b, W * 2 },
#ifdef HAVE_LCD_PRESENT_STATS
        { "plane", back_plane(), W * 2 },
#endif
    };

    put("ns a pixel. line: into one cached row; ram: a frame; plane: the "
        "framebuffer\n");
    for (unsigned k = 0; k < ARRAYLEN(kernel); k++)
    {
        for (unsigned d = 0; d < ARRAYLEN(dst); d++)
        {
            if (kernel[k].dst32 && dst[d].step)
                continue;
            put("%s, %s:", kernel[k].name, dst[d].name);
            for (int p = 0; p < P_COUNT; p++)
            {
                unsigned long c;
                if (!kernel[k].by_pattern && p != P_SOLID)
                    continue;
                px_source(k, p);
                c = px_cost(k, dst[d].px, dst[d].step);
                put(" %s %lu.%02lu", kernel[k].by_pattern ?
                    pattern_name[p] : "any", c / 100, c % 100);
            }
            put("\n");
        }
        yield();
    }
}

/* --- [engine] ----------------------------------------------------------- */

/* n presents of a rectangle through the path everything uses. */
static void present_cost(const char *name, int x, int y, int w, int h,
                         int x2, int y2, int n)
{
#ifdef HAVE_LCD_PRESENT_STATS
    struct lcd_present_stats s;
    lcd_reset_present_stats();
#endif
    for (int i = 0; i < n; i++)
    {
        uint32_t t = us_now();
        if (w == W && h == H)
            lcd_update();
        else if (i & 1)
            lcd_update_rect(x2, y2, w, h);
        else
            lcd_update_rect(x, y, w, h);
        us[i] = us_now() - t;
    }
    dist(name, n);
#ifdef HAVE_LCD_PRESENT_STATS
    lcd_get_present_stats(&s);
    if (s.frames)
        put("  copy %lu (blend %lu) flip %lu us, %lu px copied\n",
            s.copy_us_total / s.frames, s.blend_us_total / s.frames,
            s.present_us_total / s.frames,
            (unsigned long)(s.px_copied / s.frames));
#endif
    rest();
}

static const char bench_owner[2];       /* two surfaces' owners */

static void sec_engine(void)
{
    static const struct { short w, h; } size[] =
        { { W, 400 }, { W, 200 }, { W, 60 }, { 240, 240 }, { 100, 100 },
          { 32, 32 } };
    struct lcd_surface *s, *s2;
    char name[48];

    put("overlay layer in use: %s\n",
        lcd_layer_has_content(LCD_LAYER_OVERLAY) ? "yes" : "no");
    present_cost("full", 0, 0, W, H, 0, 0, 24);
    for (unsigned i = 0; i < ARRAYLEN(size); i++)
    {
        int x = (W - size[i].w) / 2, y = (H - size[i].h) / 2;
        snprintf(name, sizeof(name), "%dx%d", size[i].w, size[i].h);
        present_cost(name, x, y, size[i].w, size[i].h, x, y, 24);
    }
    /* Each plane owes what the other got: the box round both corners. */
    present_cost("32x32 in two corners by turns", 0, 0, 32, 32,
                 W - 32, H - 32, 24);

    s = lcd_surface_get(&bench_owner[0], -1, 0, 0, W, H, BENCH_Z);
    if (!s)
        put("full-screen surface: no room in the arena\n");
    for (int p = 0; s && p < P_COUNT; p++)
    {
        surface_fill(s, p, LCD_RGBPACK(200, 120, 40));
        snprintf(name, sizeof(name), "full under a %s surface",
                 pattern_name[p]);
        present_cost(name, 0, 0, W, H, 0, 0, 12);
    }
    if (s)
    {
        surface_fill(s, P_GLYPH, LCD_RGBPACK(200, 120, 40));
        s->opacity = 128;
        present_cost("full under a glyph surface at 50 %", 0, 0, W, H,
                     0, 0, 12);
        s->opacity = 255;
        s2 = lcd_surface_get(&bench_owner[1], -1, 0, 0, W, H, BENCH_Z + 1);
        if (s2)
        {
            surface_fill(s2, P_GLYPH, LCD_WHITE);
            present_cost("full under two glyph surfaces", 0, 0, W, H,
                         0, 0, 12);
            lcd_surface_put(s2);
        }
        lcd_surface_put(s);
    }
}

/* --- [draw] ------------------------------------------------------------- */

#define COST(name, n, what) do { \
        uint64_t t_ = ns_now(); \
        for (int i_ = 0; i_ < (n); i_++) { what; } \
        t_ = (ns_now() - t_) / (n); \
        put("%s: %lu us\n", name, (unsigned long)(t_ / 1000)); \
        yield(); \
    } while (0)

static void sec_draw(void)
{
    static const char text[] = "The quick brown fox jumps over";
    struct canvas_surface c = fb_canvas();
    struct canvas_rect full = { 0, 0, W, H }, card = { 40, 300, 400, 150 };
    struct canvas_rect band = { 0, 150, W, 240 };
    struct lcd_surface *s;
    struct viewport vp;
    int w, h;

    lcd_setfont(FONT_UI);
    lcd_getstringsize((const unsigned char *)text, &w, &h);
    put("text is %dx%d px\n", w, h);
    COST("clear screen", 8, lcd_clear_display());
    COST("text, screen", 16, lcd_putsxy(0, 100, (const unsigned char *)text));
    s = lcd_surface_get(&bench_owner[0], -1, 0, 100, W, 100, BENCH_Z);
    if (s)
    {
        vp = *lcd_current_viewport;
        vp.buffer = &s->fb;
        struct viewport *old = lcd_set_viewport(&vp);
        COST("text, surface", 16,
             lcd_putsxy(0, 100, (const unsigned char *)text));
        lcd_set_viewport(old);
        lcd_surface_put(s);
    }
    lcd_setfont(FONT_SYSFIXED);
    COST("text, system font", 16,
         lcd_putsxy(0, 200, (const unsigned char *)text));
    lcd_setfont(FONT_UI);
    COST("fill 480x60", 32, lcd_fillrect(0, 0, W, 60));
    COST("bitmap 240x240", 16, lcd_bitmap_part(buf_b, 0, 0, W, 120, 200,
                                               240, 240));
    COST("gradient, full", 4, canvas_gradient(&c, &full, 0x1082, 0x8410,
                                              true, true));
    COST("round card 400x150", 8,
         canvas_fill_round_rect(&c, &card, 18, 0x2104, 225));
    COST("shadow 400x150", 4,
         canvas_shadow(&c, &card, 18, 14, 0, 8, 0, 150));
    COST("blur 480x240", 4,
         canvas_blur(&c, &band, 24, buf_a, NPIX));
    fb_picture();
}

/* --- [sched] ------------------------------------------------------------ */

static void sec_sched(void)
{
    uint32_t t, last, gone = 0, worst = 0;
    int gaps[4] = { 0, 0, 0, 0 };
    long tick;
    int i, n;

    t = us_now();
    for (i = 0; i < 1000; i++)
        sink += us_now();
    put("reading the clock: %lu ns\n", (unsigned long)(us_now() - t));

    tick = current_tick;
    t = us_now();
    sleep(HZ * 2);
    put("2 s of ticks: %ld ticks in %lu us\n", current_tick - tick,
        (unsigned long)(us_now() - t));

    for (i = 0; i < 100; i++)
    {
        t = us_now();
        sleep(1);
        us[i] = us_now() - t;
    }
    dist("sleep(1)", i);
    for (i = 0; i < 50; i++)
    {
        t = us_now();
        sleep(2);
        us[i] = us_now() - t;
    }
    dist("sleep(2)", i);
    for (i = 0; i < 200; i++)
    {
        t = us_now();
        nap_us(1000);
        us[i] = us_now() - t;
    }
    dist("nanosleep 1 ms", i);

    /* What others take while this thread wants the core. */
    for (n = 0; n < 6; n++)
    {
        t = last = us_now();
        do
        {
            uint32_t now = us_now(), d = now - last;
            last = now;
            if (d > 100)
            {
                gone += d;
                worst = MAX(worst, d);
                gaps[d < 1000 ? 0 : d < 4000 ? 1 : d < 10000 ? 2 : 3]++;
            }
        } while (last - t < 400000);
        rest();
    }
    put("preempted: %lu.%lu %%, worst %lu us, gaps <1 ms %d, <4 ms %d, "
        "<10 ms %d, longer %d, in 2.4 s\n",
        (unsigned long)gone / 24000, (unsigned long)gone / 2400 % 10,
        (unsigned long)worst, gaps[0], gaps[1], gaps[2], gaps[3]);

    /* What the other Rockbox threads take when it offers it. */
    for (i = 0; i < 1000; i++)
    {
        spin_us(1000);
        t = us_now();
        yield();
        us[i] = us_now() - t;
    }
    dist("yield() after 1 ms of work", i);
}

/* --- [scene] ------------------------------------------------------------ */

#ifdef HAVE_LCD_PRESENT_STATS
static const fb_data *shown_plane(void);
#endif

/* Fixed pictures, as sums. */
static void scene_sum(const char *name)
{
    uint32_t sum;

    compose_into(buf_a);
    sum = crc_32(buf_a, NPIX * sizeof(fb_data), 0xffffffff);
    lcd_update();
    put("%s: %08lx", name, (unsigned long)sum);
#ifdef HAVE_LCD_PRESENT_STATS
    put(" on the panel's plane %s",
        crc_32(shown_plane(), NPIX * sizeof(fb_data), 0xffffffff) == sum ?
        "same" : "DIFFERENT");
#endif
    put("\n");
    rest();
}

static void sec_scene(void)
{
    struct viewport *vp = lcd_current_viewport, vs;
    struct viewport was = *vp;
    struct canvas_surface c = fb_canvas();
    struct canvas_rect r = { 0, 0, W, H };
    struct lcd_surface *s;
    int i;

    canvas_gradient(&c, &r, 0x0010, 0xc618, true, true);
    scene_sum("gradient");

    vp->drawmode = DRMODE_SOLID;
    for (i = 0; i < 40; i++)
    {
        lcd_set_foreground(LCD_RGBPACK(i * 6, 255 - i * 5, i * 37 & 255));
        lcd_fillrect(i * 11 - 20, i * 19 - 20, 97 + i, 61);
        lcd_drawrect(W - i * 12, i * 17, 80, 40 + i);
        lcd_drawline(0, i * 20, W, H - i * 9);
    }
    scene_sum("shapes");

    lcd_setfont(FONT_SYSFIXED);
    for (i = 0; i < 20; i++)
    {
        lcd_set_foreground(LCD_RGBPACK(255 - i * 9, 200, i * 12));
        lcd_set_background(LCD_RGBPACK(i * 3, 20, 60));
        vp->drawmode = i & 1 ? DRMODE_FG : DRMODE_SOLID;
        lcd_putsxy(i * 7 - 10, i * 39, (const unsigned char *)
                   "Rockbox 0123456789 {display} benchmark");
    }
    scene_sum("text");

    r = (struct canvas_rect){ 40, 420, W - 80, 150 };
    canvas_shadow(&c, &r, 18, 14, 0, 8, 0, 150);
    canvas_fill_round_rect(&c, &r, 18, 0x2104, 225);
    canvas_stroke_round_rect(&c, &r, 18, 2, 0xffff, 120);
    canvas_reflect(&c, 40, 572, &c, &r, 60, 110, 0);
    r = (struct canvas_rect){ 0, 100, W, 240 };
    canvas_blur(&c, &r, 24, buf_a, NPIX);
    scene_sum("effects");

    s = lcd_surface_get(&bench_owner[0], -1, 60, 200, 360, 300, BENCH_Z);
    if (s)
    {
        lcd_surface_veil(s, 60, 200, 360, 300, 0x001f, 0xf800, 140, NULL);
        vs = *vp;
        vs.buffer = &s->fb;
        vs.drawmode = DRMODE_FG;
        lcd_set_viewport(&vs);
        lcd_set_foreground(LCD_WHITE);
        lcd_putsxy(80, 300, (const unsigned char *)"a surface");
        lcd_set_viewport(vp);
        scene_sum("surface");
        s->dx = -35;
        s->dy = 48;
        s->opacity = 150;
        scene_sum("surface, moved, 59 %");
        lcd_surface_put(s);
    }

    /* Only the same if the theme's font is. */
    lcd_setfont(FONT_UI);
    vp->drawmode = DRMODE_FG;
    lcd_set_foreground(LCD_WHITE);
    lcd_putsxy(20, 650, (const unsigned char *)"The user's font");
    scene_sum("user font");

    *vp = was;
}

#ifdef HAVE_LCD_PRESENT_STATS
/* --- the framebuffer device --------------------------------------------- */

static int fbfd;
static struct fb_var_screeninfo var0;   /* as the driver left it */
static uint32_t frame_us;               /* the refresh, once measured */

static bool two_planes(void)
{
    return lcd_doublebuf_enabled();
}

static int shown(void)
{
    struct fb_var_screeninfo v;
    if (ioctl(fbfd, FBIOGET_VSCREENINFO, &v) < 0)
        return 0;
    return v.yoffset / H;
}

static const fb_data *shown_plane(void)
{
    return framebuffer + shown() * NPIX;
}

static fb_data *back_plane(void)
{
    return framebuffer + (two_planes() && !shown() ? NPIX : 0);
}

static bool pan(int plane)
{
    struct fb_var_screeninfo v = var0;
    v.yoffset = plane * H;
    v.activate = FB_ACTIVATE_VBL;
    return ioctl(fbfd, FBIOPAN_DISPLAY, &v) == 0;
}

static bool vsync(void)
{
    uint32_t crtc = 0;
    return ioctl(fbfd, FBIO_WAITFORVSYNC, &crtc) == 0;
}

/* The driver goes on from the plane it thinks is showing. */
static void raw_begin(void)
{
    fbfd = lcd_fb_fd();
    ioctl(fbfd, FBIOGET_VSCREENINFO, &var0);
}

static void raw_end(void)
{
    ioctl(fbfd, FBIOPAN_DISPLAY, &var0);
    lcd_update();
}

static void sec_fb(void)
{
    struct fb_fix_screeninfo f;
    struct fb_var_screeninfo *v = &var0;

    if (ioctl(fbfd, FBIOGET_FSCREENINFO, &f) < 0)
        return;
    put("id %.16s, smem %lu bytes at %08lx, line %lu\n", f.id,
        (unsigned long)f.smem_len, (unsigned long)f.smem_start,
        (unsigned long)f.line_length);
    put("type %u visual %u accel %u caps %x xpan %u ypan %u ywrap %u mmio %u\n",
        f.type, f.visual, f.accel, f.capabilities, f.xpanstep, f.ypanstep,
        f.ywrapstep, f.mmio_len);
    put("mode %ux%u virtual %ux%u offset %u,%u bpp %u nonstd %u rotate %u\n",
        v->xres, v->yres, v->xres_virtual, v->yres_virtual, v->xoffset,
        v->yoffset, v->bits_per_pixel, v->nonstd, v->rotate);
    put("red %u+%u green %u+%u blue %u+%u alpha %u+%u, %ux%u mm\n",
        v->red.offset, v->red.length, v->green.offset, v->green.length,
        v->blue.offset, v->blue.length, v->transp.offset, v->transp.length,
        v->width, v->height);
    put("pixclock %u ps, margins %u %u %u %u, sync %u %u flags %x vmode %x\n",
        v->pixclock, v->left_margin, v->right_margin, v->upper_margin,
        v->lower_margin, v->hsync_len, v->vsync_len, v->sync, v->vmode);
    if (v->pixclock)
    {
        uint64_t px = (uint64_t)(v->xres + v->left_margin + v->right_margin +
                                 v->hsync_len) *
                      (v->yres + v->upper_margin + v->lower_margin +
                       v->vsync_len);
        put("nominal refresh %lu mHz\n",
            (unsigned long)(1000000000000000ull / (px * v->pixclock)));
    }
    put("whole planes in memory: %lu, in use: %d\n",
        (unsigned long)(f.smem_len / FRAMEBUFFER_SIZE), two_planes() ? 2 : 1);
}

/* Interrupts a second while the panel is left alone or panned. */
static void irq_rate(const char *what, bool panning)
{
    static unsigned long was[64];
    int n;

    for (int pass = 0; pass < 2; pass++)
    {
        char line[200], *p, *e;
        FILE *f = fopen("/proc/interrupts", "r");

        if (!f)
            return;
        for (n = 0; n < (int)ARRAYLEN(was) && fgets(line, sizeof(line), f); )
        {
            unsigned long v;
            if (!(p = strchr(line, ':')))
                continue;
            v = strtoul(p + 1, &e, 10);
            line[strcspn(line, "\n")] = '\0';
            if (pass == 0)
                was[n] = v;
            else if (v - was[n] >= 5)
            {
                while (*e == ' ')
                    e++;
                put("%s: %lu/s %s\n", what, v - was[n], e);
            }
            n++;
        }
        fclose(f);
        if (pass == 0)
        {
            uint32_t t = us_now();
            while (us_now() - t < 1000000)
            {
                if (panning)
                {
                    vsync();
                    pan(!shown() && two_planes());
                }
                else
                    nap_us(10000);
            }
        }
    }
}

/* How long pan and wait take, alone and in either order. Taken in runs,
 * with the audio thread let in between. */
static uint32_t pace(const char *name, bool wait1, bool panned, bool wait2)
{
    uint32_t t = us_now();
    int n = 0, plane = shown();

    for (int i = 0; i < 120 && !stop; i++)
    {
        bool ok = true;
        if (wait1)
            ok = vsync();
        if (panned)
        {
            plane = two_planes() ? !plane : plane;
            ok = pan(plane) && ok;
        }
        if (wait2)
            ok = vsync() && ok;
        if (!ok)
        {
            put("%s: failed, errno %d\n", name, errno);
            return 0;
        }
        us[n++] = us_now() - t;
        if (i % 30 == 29)
        {
            rest();
            /* the first one after a rest starts anywhere in a refresh */
            if (wait1 || wait2)
                vsync();
        }
        t = us_now();
    }
    return dist(name, n);
}

static void sec_vsync(void)
{
    uint32_t p, wp, pw;
    int blocks = 0;

    frame_us = pace("wait", true, false, false);
    p = pace("pan", false, true, false);
    wp = pace("wait, pan", true, true, false);
    pw = pace("pan, wait", false, true, true);
    if (frame_us < 2000)
    {
        put("RESULT the vsync wait does not wait\n");
        frame_us = p > 2000 ? p : 16129;
    }
    put("RESULT refresh %lu mHz\n", 1000000000ul / frame_us);
    put("RESULT vblanks a frame: pan %lu.%lu, wait+pan %lu.%lu, "
        "pan+wait %lu.%lu\n",
        (unsigned long)p / frame_us, (unsigned long)p * 10 / frame_us % 10,
        (unsigned long)(wp + frame_us / 20) / frame_us,
        (unsigned long)(wp + frame_us / 20) * 10 / frame_us % 10,
        (unsigned long)(pw + frame_us / 20) / frame_us,
        (unsigned long)(pw + frame_us / 20) * 10 / frame_us % 10);

    /* Pan at a known time after a vblank: how long is it held, and how
     * long until the wait next returns. */
    for (uint32_t late = 0; late + 1000 < frame_us; late += 2000)
    {
        uint32_t held[5], next[5];
        for (int i = 0; i < 5; i++)
        {
            uint32_t t;
            vsync();
            t = us_now();
            nap_us(late > 1000 ? late - 1000 : 0);
            while (us_now() - t < late)
                ;
            t = us_now();
            pan(two_planes() && !shown());
            held[i] = us_now() - t;
            t = us_now();
            vsync();
            next[i] = us_now() - t;
        }
        qsort(held, 5, sizeof(*held), cmp_u32);
        qsort(next, 5, sizeof(*next), cmp_u32);
        put("pan %lu us after a vblank: held %lu us, next vblank %lu us on\n",
            (unsigned long)late, (unsigned long)held[2],
            (unsigned long)next[2]);
        if (held[2] > 1500)
            blocks++;
    }
    put("RESULT pan %s\n", blocks > 2 ? "waits for a vblank itself" :
                           "returns at once");
    irq_rate("irq, idle", false);
    irq_rate("irq, panning", true);
}

/* The rate a frame of so much work reaches, waiting as the driver does
 * and with the pan alone. */
static void sec_pace(void)
{
    for (int ms = 0; ms <= 24 && !stop; ms += 2)
    {
        uint32_t avg[2];
        for (int mode = 0; mode < 2; mode++)
        {
            uint32_t t;
            int plane = shown();
            vsync();
            t = us_now();
            for (int i = 0; i < 30; i++)
            {
                spin_us(ms * 1000);
                if (mode == 0)
                    vsync();
                plane = two_planes() ? !plane : plane;
                pan(plane);
            }
            avg[mode] = (us_now() - t) / 30;
            rest();
        }
        put("%d ms of work: %lu us a frame with wait+pan, %lu with pan\n", ms,
            (unsigned long)avg[0], (unsigned long)avg[1]);
    }
}

/* --- [planes] ----------------------------------------------------------- */

static uint32_t seed;

static int rnd(int n)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % n;
}

static void rnd_rect(struct canvas_rect *r, int maxw, int maxh)
{
    r->w = 1 + rnd(rnd(3) ? maxw / 6 : maxw);
    r->h = 1 + rnd(rnd(3) ? maxh / 6 : maxh);
    r->x = rnd(maxw - r->w + 1);
    r->y = rnd(maxh - r->h + 1);
}

/* Does the plane on the panel hold what the engine meant? */
static bool plane_right(const char *op, int n)
{
    const fb_data *p = shown_plane();
    int x1 = W, y1 = H, x2 = 0, y2 = 0, bad = 0;

    compose_into(buf_a);
    if (!memcmp(p, buf_a, NPIX * sizeof(fb_data)))
        return true;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            if (p[y * W + x] != buf_a[y * W + x])
            {
                bad++;
                x1 = MIN(x1, x); y1 = MIN(y1, y);
                x2 = MAX(x2, x + 1); y2 = MAX(y2, y + 1);
            }
    put("WRONG after step %d, %s: %d px in %dx%d at %d,%d\n", n, op, bad,
        x2 - x1, y2 - y1, x1, y1);
    return false;
}

/* Everything that reaches the panel, in a random order that is the same
 * every time, each step presenting exactly what it changed. */
#define PLANE_STEPS 160
static void sec_planes(void)
{
    struct lcd_surface *s = lcd_surface_get(&bench_owner[0], -1, 90, 250,
                                            300, 200, BENCH_Z);
    int wrong = 0, i;

    seed = 20250101;
    fb_picture();
    lcd_update();
    for (i = 0; i < PLANE_STEPS && !stop; i++)
    {
        struct canvas_rect r, q;
        const char *op;
        fb_data c = rnd(0x10000) | 2;       /* never the key */

        rnd_rect(&r, W, H);
        switch (s ? rnd(8) : rnd(4))
        {
        case 0:
        case 1:
            op = "a rectangle";
            fb_fill(r.x, r.y, r.w, r.h, c);
            lcd_update_rect(r.x, r.y, r.w, r.h);
            break;
        case 2:
            op = "a full update";
            fb_fill(r.x, r.y, r.w, r.h, c);
            lcd_update();
            break;
        case 3:
            op = "one owed, one presented";
            fb_fill(r.x, r.y, r.w, r.h, c);
            lcd_update_rect_owe(r.x, r.y, r.w, r.h);
            rnd_rect(&q, W, H);
            fb_fill(q.x, q.y, q.w, q.h, ~c | 2);
            lcd_update_rect(q.x, q.y, q.w, q.h);
            break;
        case 4:
            op = "drawing in a surface";
            rnd_rect(&r, s->w, s->h);
            for (int y = r.y; y < r.y + r.h; y++)
            {
                fb_data *p = s->fb.fb_ptr + (size_t)(s->y + y) * W + s->x;
                unsigned char *cov = lcd_surface_coverage(p);
                for (int x = r.x; x < r.x + r.w; x++)
                {
                    p[x] = c;
                    cov[x] = cover(P_GLYPH, x) | 64;
                }
            }
            lcd_update_rect(s->x + s->dx + r.x, s->y + s->dy + r.y, r.w, r.h);
            break;
        case 5:
            op = "moving a surface";
            r = (struct canvas_rect){ s->x + s->dx, s->y + s->dy, s->w, s->h };
            s->dx = rnd(300) - 150;
            s->dy = rnd(700) - 350;
            q = (struct canvas_rect){ s->x + s->dx, s->y + s->dy, s->w, s->h };
            canvas_rect_union(&r, &q);
            lcd_update_rect(r.x, r.y, r.w, r.h);
            break;
        case 6:
            op = "a surface's opacity";
            s->opacity = rnd(256);
            lcd_update_rect(s->x + s->dx, s->y + s->dy, s->w, s->h);
            break;
        default:
            op = "a veil";
            lcd_surface_clear(s);
            lcd_surface_veil(s, s->x + 10, s->y + 10, s->w - 20, s->h - 20,
                             c, ~c, 40 + rnd(200), NULL);
            lcd_update_rect(s->x + s->dx, s->y + s->dy, s->w, s->h);
            break;
        }
        if (!plane_right(op, i))
        {
            if (++wrong == 8)
                break;
            lcd_update();       /* start the next from a clean sheet */
        }
        if (i % 20 == 19)
            rest();
    }
    put("RESULT planes: %d wrong in %d steps\n", wrong, i);
    if (s)
        lcd_surface_put(s);
}

/* --- [power], [probe]: last, because they could go wrong ---------------- */

static void sec_power(void)
{
    uint32_t t;

    for (int i = 0; i < 10; i++)
    {
        t = us_now();
        backlight_hw_brightness(global_settings.brightness);
        us[i] = us_now() - t;
    }
    dist("setting the brightness", 10);
    for (int i = 0; i < 2; i++)
    {
        t = us_now();
        backlight_hw_off();
        t = us_now() - t;
        put("blank: %lu us\n", (unsigned long)t);
        fsync(out);
        sleep(HZ / 2);
        t = us_now();
        backlight_hw_on();
        t = us_now() - t;
        put("unblank: %lu us", (unsigned long)t);
        t = us_now();
        vsync();
        put(", next vblank %lu us on\n", (unsigned long)(us_now() - t));
        fb_picture();
        lcd_update();
        put("picture after it: %s\n",
            plane_right("unblanking", i) ? "right" : "WRONG");
    }
}

/* Ask for a mode without setting it, and make sure of that. */
static void probe(const char *what, struct fb_var_screeninfo v)
{
    struct fb_var_screeninfo now;
    int rc;

    v.activate = FB_ACTIVATE_TEST;
    put("%s: ", what);
    fsync(out);
    rc = ioctl(fbfd, FBIOPUT_VSCREENINFO, &v);
    if (rc < 0)
        put("refused, errno %d\n", errno);
    else
        put("gives %ux%u virtual %ux%u bpp %u alpha %u\n", v.xres, v.yres,
            v.xres_virtual, v.yres_virtual, v.bits_per_pixel,
            v.transp.length);
    if (ioctl(fbfd, FBIOGET_VSCREENINFO, &now) < 0 ||
        now.bits_per_pixel != var0.bits_per_pixel ||
        now.xres != var0.xres || now.yres != var0.yres ||
        now.xres_virtual != var0.xres_virtual ||
        now.yres_virtual != var0.yres_virtual)
    {
        v = var0;
        v.activate = FB_ACTIVATE_NOW;
        rc = ioctl(fbfd, FBIOPUT_VSCREENINFO, &v);
        put("  ASKING CHANGED THE MODE, put back: %s\n",
            rc < 0 ? "FAILED" : "yes");
    }
}

static void sec_probe(void)
{
    struct fb_var_screeninfo v = var0;

    probe("the mode it has", v);
    v.yres_virtual = H * 3;
    probe("three planes", v);
    v = var0;
    v.bits_per_pixel = 32;
    probe("32 bpp", v);
    v = var0;
    v.bits_per_pixel = 24;
    probe("24 bpp", v);
    v = var0;
    v.xres_virtual = W * 2;
    probe("twice as wide", v);
}

/* --- eyes --------------------------------------------------------------- */

static void plane_fill(fb_data *plane, int x, int y, int w, int h, fb_data c)
{
    for (; h > 0; h--, y++)
        for (int i = 0; i < w; i++)
            plane[y * W + x + i] = c;
}

/* A white bar crossing at a constant speed, straight into the planes. */
enum { BAR_WAIT_PAN, BAR_PAN, BAR_FRONT };

static void raw_bar(int mode, int every)
{
    int was[2] = { 0, 0 }, plane = shown();
    uint32_t start = us_now();

    memset(framebuffer, 0, FRAMEBUFFER_SIZE * (two_planes() ? 2 : 1));
    for (int i = 0; us_now() - start < 4000000; i++)
    {
        int x = i * BAR_STEP * every % (W - BAR_W) & ~1;
        if (mode != BAR_FRONT && two_planes())
            plane = !plane;
        plane_fill(framebuffer + plane * NPIX, was[plane], 0, BAR_W, H, 0);
        plane_fill(framebuffer + plane * NPIX, x, 0, BAR_W, H, LCD_WHITE);
        was[plane] = x;
        for (int k = 1; k < every; k++)
            vsync();
        if (mode == BAR_WAIT_PAN)
            vsync();
        pan(plane);
        if (mode == BAR_FRONT)
            nap_us(frame_us * 9 / 10);
    }
    raw_end();
}

static void eye_flip(void)  { raw_bar(BAR_WAIT_PAN, 1); }
static void eye_pan(void)   { raw_bar(BAR_PAN, 1); }
static void eye_front(void) { raw_bar(BAR_FRONT, 1); }

static void eye_rates(void)
{
    raw_bar(BAR_WAIT_PAN, 2);
    raw_bar(BAR_WAIT_PAN, 1);
}

/* Written, panned to, and then nothing touches memory: a line of the
 * cache that never reached it stays on the panel as a dash. */
static void eye_cache(void)
{
    for (int i = 0; i < 4; i++)
    {
        int plane = two_planes() && !shown();
        fb_data *p = framebuffer + plane * NPIX;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
                p[y * W + x] = ((x >> 5) ^ (y >> 5) ^ i) & 1 ? 0x39e7 : 0xc618;
        vsync();
        pan(plane);
        nap_us(1500000);
    }
    raw_end();
}
#endif /* HAVE_LCD_PRESENT_STATS */

/* The bar again, the way a screen would draw it. */
static void engine_bar(bool full)
{
    uint32_t start = us_now();
    int was = 0;

    memset(FB, 0, NPIX * sizeof(fb_data));
    lcd_update();
    for (int i = 0; us_now() - start < 4000000; i++)
    {
        int x = i * BAR_STEP % (W - BAR_W);
        int x1 = MIN(x, was), x2 = MAX(x, was) + BAR_W;
        fb_fill(was, 0, BAR_W, H, 0);
        fb_fill(x, 0, BAR_W, H, LCD_WHITE);
        was = x;
        if (full)
            lcd_update();
        else
            lcd_update_rect(x1, 0, x2 - x1, H);
    }
}

static void eye_rect(void) { engine_bar(false); }
static void eye_full(void) { engine_bar(true); }

/* A still picture, presented over and over in every way there is. */
static void eye_steady(void)
{
    struct lcd_surface *s;
    uint32_t start = us_now();

    fb_picture();
    s = lcd_surface_get(&bench_owner[0], -1, 90, 250, 300, 200, BENCH_Z);
    if (s)
        surface_fill(s, P_SOLID, LCD_RGBPACK(220, 140, 40));
    lcd_update();
    for (int i = 0; us_now() - start < 4000000; i++)
    {
        if (i % 16 == 15)
            lcd_update();
        else if (i & 1)
            lcd_update_rect(100, 260, 40, 40);
        else
            lcd_update_rect(20, 700, 40, 40);
    }
    if (s)
        lcd_surface_put(s);
}

static void eye_banding(void)
{
    struct canvas_surface c = fb_canvas();
    struct canvas_rect left = { 0, 0, W / 2, H }, right = { W / 2, 0, W / 2, H };
    canvas_gradient(&c, &left, 0x0000, 0x4208, true, false);
    canvas_gradient(&c, &right, 0x0000, 0x4208, true, true);
    lcd_update();
    sleep(HZ * 4);
}

static void eye_colours(void)
{
    static const struct { const char *name; fb_data c; } col[] =
    {
        { "RED", LCD_RGBPACK(255, 0, 0) }, { "GREEN", LCD_RGBPACK(0, 255, 0) },
        { "BLUE", LCD_RGBPACK(0, 0, 255) }, { "WHITE", LCD_WHITE },
        { "GREY", LCD_RGBPACK(128, 128, 128) },
    };
    lcd_setfont(FONT_SYSFIXED);
    lcd_set_drawmode(DRMODE_FG);
    lcd_set_foreground(LCD_BLACK);
    for (int i = 0; i < (int)ARRAYLEN(col); i++)
    {
        fb_fill(0, i * H / 5, W, H / 5, col[i].c);
        lcd_putsxy(20, i * H / 5 + 20, (const unsigned char *)col[i].name);
    }
    lcd_set_drawmode(DRMODE_SOLID);
    lcd_setfont(FONT_UI);
    lcd_update();
    sleep(HZ * 4);
}

static void eye_edges(void)
{
    memset(FB, 0, NPIX * sizeof(fb_data));
    fb_fill(0, 0, W, 1, LCD_WHITE);
    fb_fill(0, H - 1, W, 1, LCD_WHITE);
    fb_fill(0, 0, 1, H, LCD_WHITE);
    fb_fill(W - 1, 0, 1, H, LCD_WHITE);
    lcd_update();
    sleep(HZ * 5);
}

#ifdef HAVE_LCD_PRESENT_STATS
/* The touch panel's own events, on a descriptor of our own, so nothing is
 * taken from the player's. */
static int touch_open(void)
{
    char path[32], name[48] = "";
    int fd;

    for (int i = 0; i < 8; i++)
    {
        unsigned char bits[ABS_CNT / 8 + 1] = { 0 };
        int clock = CLOCK_MONOTONIC;

        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            continue;
        ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(bits)), bits);
        if (!(bits[ABS_MT_POSITION_X / 8] & (1 << ABS_MT_POSITION_X % 8)) &&
            !(bits[ABS_X / 8] & (1 << ABS_X % 8)))
        {
            close(fd);
            continue;
        }
        ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
        put("%s: %s, event clock %s\n", path, name,
            ioctl(fd, EVIOCSCLOCKID, &clock) ? "NOT SET" : "monotonic");
        for (int a = 0; a < ABS_CNT; a++)
        {
            struct input_absinfo info;
            if (bits[a / 8] & (1 << a % 8) &&
                ioctl(fd, EVIOCGABS(a), &info) == 0)
                put("axis %02x: %d to %d, fuzz %d, resolution %d\n", a,
                    info.minimum, info.maximum, info.fuzz, info.resolution);
        }
        return fd;
    }
    return -1;
}

static void touch_dist(const char *name, const uint32_t *v, int n)
{
    memcpy(us, v, n * sizeof(*us));
    dist(name, n);
}

/* Follow the finger for five seconds, with small updates or, to see what
 * a busy display does to the touch panel, with full ones. */
static void touch_run(int fd, bool full)
{
    uint32_t *every = (uint32_t *)buf_a, *late = (uint32_t *)buf_b;
    uint32_t *shown_after = every + MAX_SAMPLES;
    uint32_t start = us_now(), last = 0, stamp = 0;
    int ns = 0, nl = 0, np = 0, dropped = 0, x = 0, y = 0, bx = 0, by = 0;
    int jump = 0, px = -1, py = -1;
    struct input_event ev[32];
    struct pollfd pfd = { fd, POLLIN, 0 };

    memset(FB, 0, NPIX * sizeof(fb_data));
    lcd_update();
    while (read(fd, ev, sizeof(ev)) > 0)
        ;                                       /* whatever went before */
    while (us_now() - start < 8000000)
    {
        int n, x1, y1;
        bool fresh = false;

        poll(&pfd, 1, 20);
        while ((n = read(fd, ev, sizeof(ev))) >= (int)sizeof(*ev))
            for (int i = 0; i < n / (int)sizeof(*ev); i++)
            {
                if (ev[i].type == EV_ABS && (ev[i].code == ABS_MT_POSITION_X ||
                                             ev[i].code == ABS_X))
                    x = ev[i].value;
                else if (ev[i].type == EV_ABS &&
                         (ev[i].code == ABS_MT_POSITION_Y ||
                          ev[i].code == ABS_Y))
                    y = ev[i].value;
                else if (ev[i].type == EV_SYN && ev[i].code == SYN_DROPPED)
                    dropped++;
                else if (ev[i].type == EV_SYN && ev[i].code == SYN_REPORT)
                {
                    stamp = (uint32_t)(ev[i].input_event_sec * 1000000ull +
                                       ev[i].input_event_usec);
                    /* a gap longer than this is a finger lifted */
                    if (last && stamp - last < 200000 && ns < MAX_SAMPLES)
                    {
                        every[ns++] = stamp - last;
                        jump = MAX(jump, MAX(abs(x - px), abs(y - py)));
                    }
                    if (nl < MAX_SAMPLES)
                        late[nl++] = us_now() - stamp;
                    last = stamp;
                    px = x; py = y;
                    fresh = true;
                }
            }
        if (!fresh && !full)
            continue;
        x1 = MAX(0, MIN(W - 64, x - 32));
        y1 = MAX(0, MIN(H - 64, y - 32));
        fb_fill(bx, by, 64, 64, 0);
        fb_fill(x1, y1, 64, 64, LCD_WHITE);
        if (full)
            lcd_update();
        else
        {
            struct canvas_rect r = { bx, by, 64, 64 }, q = { x1, y1, 64, 64 };
            canvas_rect_union(&r, &q);
            lcd_update_rect(r.x, r.y, r.w, r.h);
        }
        if (fresh && np < MAX_SAMPLES)
            shown_after[np++] = us_now() - stamp;
        bx = x1; by = y1;
    }
    put("%s updates, %d samples, %d dropped, biggest jump %d px\n",
        full ? "full" : "small", nl, dropped, jump);
    touch_dist("  between samples", every, ns);
    touch_dist("  sample to read", late, nl);
    touch_dist("  sample to flip", shown_after, np);
    rest();
}
#endif /* HAVE_LCD_PRESENT_STATS */

/* Worded so that yes is the right answer to all but the second, which is
 * broken on purpose: a yes there means tearing cannot be seen, and says
 * nothing for the others. */
static const struct
{
    const char *key, *tell, *ask;
    void (*show)(void);
} eye[] =
{
#ifdef HAVE_LCD_PRESENT_STATS
    { "tear.wait+pan", "Watch the bar cross", "Bar stayed in one piece?",
      eye_flip },
    { "tear.on purpose", "Watch the bar cross", "Bar stayed in one piece?",
      eye_front },
    { "tear.pan", "Watch the bar cross", "Bar stayed in one piece?", eye_pan },
#endif
    { "tear.engine rect", "Watch the bar cross", "Bar stayed in one piece?",
      eye_rect },
    { "tear.engine full", "Watch the bar cross", "Bar stayed in one piece?",
      eye_full },
#ifdef HAVE_LCD_PRESENT_STATS
    { "half rate", "The bar crosses twice over, 4 s each",
      "Second go smoother?", eye_rates },
    { "cache", "Look for specks and dashes", "Squares were clean?",
      eye_cache },
#endif
    { "steady", "Nothing should move or flicker", "Picture held still?",
      eye_steady },
    { "dither", "Compare the left half and the right",
      "Right half smoother?", eye_banding },
    { "colours", "Read the names of the colours", "Names match colours?",
      eye_colours },
    { "edges", "Look for a thin line on every edge", "All four edges seen?",
      eye_edges },
};

static const char *answer[] = { "Yes", "No", "Not sure", "Show it again" };

static const char *answer_name(int sel, void *data, char *buf, size_t len)
{
    (void)data; (void)buf; (void)len;
    return answer[sel];
}

static void screen_begin(void)
{
    /* Only this thread presents, and nothing dims or moves under it. */
    lcd_transition_cancel();
    lcd_scroll_stop();
    lcd_set_viewport(NULL);
    lcd_present_hold(true);
    backlight_set_timeout(0);
#if CONFIG_CHARGING
    backlight_set_timeout_plugged(0);
#endif
    backlight_on();
}

static void screen_end(void)
{
    lcd_set_viewport(NULL);
    lcd_set_drawmode(DRMODE_SOLID);
    lcd_set_foreground(global_settings.fg_color);
    lcd_set_background(global_settings.bg_color);
    lcd_setfont(FONT_UI);
    lcd_present_hold(false);
    backlight_set_timeout(global_settings.backlight_timeout);
#if CONFIG_CHARGING
    backlight_set_timeout_plugged(global_settings.backlight_timeout_plugged);
#endif
    lcd_clear_display();
    lcd_update();
}

static void run_eyes(void)
{
    struct simplelist_info info;

    put("\n[eyes]\n");
    for (unsigned i = 0; i < ARRAYLEN(eye) && !stop; i++)
    {
        int a;
        do
        {
            screen_begin();
            splashf(HZ * 2, "%d of %d: %s", i + 1, (int)ARRAYLEN(eye),
                    eye[i].tell);
#ifdef HAVE_LCD_PRESENT_STATS
            raw_begin();
#endif
            eye[i].show();
            screen_end();
            check_buttons();
            if (stop)
                return;
            simplelist_info_init(&info, (char *)eye[i].ask, ARRAYLEN(answer),
                                 NULL);
            info.get_name = answer_name;
            if (simplelist_show_list(&info))
                stop = true;            /* USB */
            a = info.selection;
        } while (a == (int)ARRAYLEN(answer) - 1);
        if (a < 0)
            stop = true;
        else
            put("%s: %s\n", eye[i].key, answer[a]);
        fsync(out);
    }
#ifdef HAVE_LCD_PRESENT_STATS
    if (!stop)
    {
        int fd;
        put("\n[touch]\n");
        fd = touch_open();
        if (fd >= 0)
        {
            screen_begin();
            splash(HZ * 2, "Circle a finger on the screen for 16 s");
            touch_run(fd, false);
            touch_run(fd, true);
            screen_end();
            close(fd);
            check_buttons();
        }
        else
            put("no touch panel found\n");
    }
#endif
}

static void run_measure(void)
{
    static const struct { const char *name; void (*run)(void); } sec[] =
    {
        { "env", sec_env },
#ifdef HAVE_LCD_PRESENT_STATS
        { "fb", sec_fb },
        { "vsync", sec_vsync },
        { "pace", sec_pace },
#endif
        { "mem", sec_mem },
        { "px", sec_px },
        { "engine", sec_engine },
        { "draw", sec_draw },
        { "sched", sec_sched },
        { "scene", sec_scene },
#ifdef HAVE_LCD_PRESENT_STATS
        { "planes", sec_planes },
        { "power", sec_power },
        { "probe", sec_probe },
#endif
    };

    screen_begin();
#ifdef HAVE_LCD_PRESENT_STATS
    raw_begin();
#endif
    for (unsigned i = 0; i < ARRAYLEN(sec) && section(sec[i].name); i++)
    {
        sec[i].run();
#ifdef HAVE_LCD_PRESENT_STATS
        raw_end();
        raw_begin();
#endif
    }
    screen_end();
}

/* --- the trace ---------------------------------------------------------- */

#ifdef HAVE_LCD_PRESENT_STATS
static struct lcd_present_rec trace[4096];
static bool tracing;

static void trace_save(void)
{
    static const char * const part[] =
        { "under 2 %", "2 to 10 %", "10 to 50 %", "over 50 %", "full" };
    struct { unsigned id; int n; } thread[8];
    int n = lcd_present_trace_count(), nt = 0, i, k;

    lcd_present_trace(NULL, 0);
    tracing = false;
    if (!n || !report_open("trace_"))
        return;
    put("wps %s\naudio %d\n", global_settings.wps_file, audio_status());
    put("\n[trace]\n%d presents in %lu ms\n", n,
        (unsigned long)(trace[n - 1].start_us - trace[0].start_us) / 1000);

    /* Only gaps short enough to be one motion. */
    for (i = 1, k = 0; i < n; i++)
        if (trace[i].start_us - trace[i - 1].start_us < 200000)
            us[k++] = trace[i].start_us - trace[i - 1].start_us;
    dist("between presents under 200 ms apart", k);
    for (int c = 0; c < (int)ARRAYLEN(part); c++)
    {
        static const int upto[] = { NPIX / 50, NPIX / 10, NPIX / 2, NPIX - 1,
                                    NPIX };
        char name[48];
        uint64_t px = 0;
        for (i = k = 0; i < n; i++)
        {
            int area = trace[i].w * trace[i].h;
            if (area > upto[c] || (c && area <= upto[c - 1]))
                continue;
            px += trace[i].px;
            us[k++] = trace[i].copy_us + trace[i].flip_us;
        }
        if (!k)
            continue;
        snprintf(name, sizeof(name), "%s of the screen", part[c]);
        dist(name, k);
        put("  copied %lu px each\n", (unsigned long)(px / k));
    }
    for (i = 0; i < n; i++)
    {
        for (k = 0; k < nt && thread[k].id != trace[i].thread; k++)
            ;
        if (k == nt && nt < (int)ARRAYLEN(thread))
        {
            thread[nt].id = trace[i].thread;
            thread[nt++].n = 0;
        }
        if (k < nt)
            thread[k].n++;
    }
    for (k = 0; k < nt; k++)
        put("thread %x: %d presents\n", thread[k].id, thread[k].n);

    put("\nstart_us,thread,x,y,w,h,px,copy_us,blend_us,flip_us\n");
    for (i = 0; i < n; i++)
        put("%lu,%x,%d,%d,%d,%d,%lu,%lu,%lu,%lu\n",
            (unsigned long)(trace[i].start_us - trace[0].start_us),
            trace[i].thread, trace[i].x, trace[i].y, trace[i].w, trace[i].h,
            (unsigned long)trace[i].px, (unsigned long)trace[i].copy_us,
            (unsigned long)trace[i].blend_us, (unsigned long)trace[i].flip_us);
    report_close();
}
#endif /* HAVE_LCD_PRESENT_STATS */

/* --- the menu ----------------------------------------------------------- */

static const char *menu_name(int sel, void *data, char *buf, size_t len)
{
    (void)data;
    switch (sel)
    {
    case 0: return "Measure (2 min)";
    case 1: return "Check by eye (3 min)";
    }
#ifdef HAVE_LCD_PRESENT_STATS
    if (tracing)
        snprintf(buf, len, "Save trace (%d)", lcd_present_trace_count());
    else
        snprintf(buf, len, "Trace normal use");
#else
    (void)buf; (void)len;
#endif
    return buf;
}

bool display_bench(void)
{
    struct simplelist_info info;
    unsigned char *buf;
    size_t size;

    simplelist_info_init(&info, "Display Benchmark", 2, NULL);
#ifdef HAVE_LCD_PRESENT_STATS
    info.count = 3;
#endif
    info.get_name = menu_name;
    while (1)
    {
        if (simplelist_show_list(&info))
            return true;
        if (info.selection < 0)
            return false;

        buf = plugin_get_buffer(&size);
        ALIGN_BUFFER(buf, size, 64);
        if (size < NPIX * 5 + MAX_SAMPLES * sizeof(*us))
        {
            splash(HZ * 2, "A plugin has the memory");
            continue;
        }
        buf_a = (fb_data *)buf;
        buf_b = buf_a + NPIX;
        buf_cov = (unsigned char *)(buf_b + NPIX);
        us = (uint32_t *)(buf_cov + NPIX);
        stop = false;

#ifdef HAVE_LCD_PRESENT_STATS
        if (info.selection == 2)
        {
            if (tracing)
                trace_save();
            else
            {
                lcd_present_trace(trace, ARRAYLEN(trace));
                tracing = true;
                splash(HZ * 3, "Use the player for a minute, then come back "
                               "here to save");
                continue;
            }
        }
        else
#endif
        if (report_open(info.selection ? "eyes_" : "measure_"))
        {
            if (info.selection)
                run_eyes();
            else
                run_measure();
            report_close();
        }
        else
            report[0] = '\0';
        if (held_event)
        {
            button_queue_post(held_event, held_data);
            held_event = 0;
            continue;
        }
        splashf(HZ * 4, report[0] ? "Saved %s" : "Cannot write to the card%s",
                report);
    }
}

#endif /* HAVE_LCD_LAYERS */
