/* The R1's framebuffer driver and the display benchmark against a panel
 * that is not there.
 *
 * A flash is the expensive way to find out that the benchmark hangs, or
 * that it would call a broken display fine. So it runs here first, on a
 * panel whose refresh, pan and faults are set by the test: it has to
 * report the numbers this panel was given, and to notice each fault.
 *
 * Time is virtual. Reading the clock costs two microseconds, and only that
 * and sleeping move it, so a run is quick and always the same. */

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <linux/fb.h>
#include <linux/input.h>

#include "config.h"
#include "system.h"
#include "kernel.h"
#include "lcd.h"
#include "lcd-layers.h"
#include "lcd-target.h"
#include "settings.h"
#include "list.h"
#include "display_bench.h"

/* The files here are the host's. */
#undef open
#undef close
#undef read
#undef creat
#undef mkdir
#undef rename

#define W LCD_WIDTH
#define H LCD_HEIGHT
#define PLANE (W * H * sizeof(fb_data))
#define FBIO_WAITFORVSYNC_ _IOW('F', 0x20, uint32_t)

/* --- the panel ---------------------------------------------------------- */

static struct
{
    unsigned period_us;
    bool no_vsync;              /* the ioctl is not there */
    bool pan_waits;             /* a pan returns at the next vblank */
    bool probe_bites;           /* asking for a mode sets it */
    int lose_rows;              /* a partial copy drops this many rows */
    bool stale_plane;           /* a pan scribbles on the plane it shows */
} fault;

static uint64_t now_ns = 1000000000;
static struct fb_var_screeninfo var;
static fb_data planes[2 * W * H];
static int pans;

#define FB_FD    900
#define TOUCH_FD 901

static void next_vblank(void)
{
    uint64_t p = fault.period_us * 1000ull;
    now_ns = (now_ns / p + 1) * p;
}

int __wrap_open(const char *path, int flags, ...)
{
    (void)flags;
    if (!strcmp(path, "/dev/fb0"))
        return FB_FD;
    if (!strcmp(path, "/dev/input/event1"))
        return TOUCH_FD;
    errno = ENOENT;
    return -1;
}

int __real_close(int fd);
int __wrap_close(int fd)
{
    return fd == FB_FD || fd == TOUCH_FD ? 0 : __real_close(fd);
}

void *__wrap_mmap(void *a, size_t n, int prot, int flags, int fd, off_t off)
{
    (void)a; (void)n; (void)prot; (void)flags; (void)off;
    return fd == FB_FD ? (void *)planes : MAP_FAILED;
}

static int touch_ioctl(unsigned long req, void *arg)
{
    if (req == EVIOCSCLOCKID)
        return 0;
    if (_IOC_NR(req) == _IOC_NR(EVIOCGNAME(0)))
        return sprintf(arg, "fake touch");
    if (_IOC_NR(req) == 0x20 + EV_ABS)
    {
        unsigned char *b = arg;
        b[ABS_MT_POSITION_X / 8] |= 1 << ABS_MT_POSITION_X % 8;
        b[ABS_MT_POSITION_Y / 8] |= 1 << ABS_MT_POSITION_Y % 8;
        return 0;
    }
    if (_IOC_NR(req) >= 0x40 && _IOC_NR(req) < 0x40 + ABS_CNT)
    {
        struct input_absinfo *i = arg;
        memset(i, 0, sizeof(*i));
        i->maximum = _IOC_NR(req) == 0x40 + ABS_MT_POSITION_X ? 479 : 799;
        return 0;
    }
    errno = EINVAL;
    return -1;
}

int __wrap_ioctl(int fd, unsigned long req, ...)
{
    va_list ap;
    void *arg;

    va_start(ap, req);
    arg = va_arg(ap, void *);
    va_end(ap);

    if (fd == TOUCH_FD)
        return touch_ioctl(req, arg);
    if (req == FBIOGET_VSCREENINFO)
        *(struct fb_var_screeninfo *)arg = var;
    else if (req == FBIOGET_FSCREENINFO)
    {
        struct fb_fix_screeninfo *f = arg;
        memset(f, 0, sizeof(*f));
        strcpy(f->id, "fakefb");
        f->smem_len = sizeof(planes);
        f->line_length = W * sizeof(fb_data);
        f->ypanstep = 1;
    }
    else if (req == FBIOPUT_VSCREENINFO)
    {
        struct fb_var_screeninfo *v = arg;
        bool test = (v->activate & FB_ACTIVATE_MASK) == FB_ACTIVATE_TEST;
        if (v->bits_per_pixel != 16 || v->yres_virtual > 2 * H)
        {
            if (test && fault.probe_bites)
                var.yres_virtual = H;
            errno = EINVAL;
            return -1;
        }
        if (!test)
            var = *v;
    }
    else if (req == FBIOPAN_DISPLAY)
    {
        struct fb_var_screeninfo *v = arg;
        if (v->yoffset + H > var.yres_virtual)
        {
            errno = EINVAL;
            return -1;
        }
        var.yoffset = v->yoffset;
        pans++;
        now_ns += 50000;
        if (fault.pan_waits)
            next_vblank();
        if (fault.stale_plane && pans % 50 == 0)
            planes[v->yoffset * W + 12345] ^= 0x0810;
    }
    else if (req == FBIO_WAITFORVSYNC_)
    {
        if (fault.no_vsync)
        {
            errno = ENOTTY;
            return -1;
        }
        next_vblank();
    }
    else
    {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

/* A finger going round: a sample every 8 ms. */
#define TOUCH_NS 8000000ull
static uint64_t touch_read;             /* time of the last sample read */

int __wrap_poll(struct pollfd *p, nfds_t n, int ms)
{
    uint64_t due = (touch_read / TOUCH_NS + 1) * TOUCH_NS;
    uint64_t end = now_ns + ms * 1000000ull;
    (void)p; (void)n;
    if (now_ns < due)
        now_ns = MIN(due, end);
    return now_ns >= due;
}

ssize_t __real_read(int fd, void *buf, size_t n);
ssize_t __wrap_read(int fd, void *buf, size_t n)
{
    struct input_event *e = buf;
    uint64_t due = (touch_read / TOUCH_NS + 1) * TOUCH_NS;
    int step;

    if (fd != TOUCH_FD)
        return __real_read(fd, buf, n);
    if (now_ns < due)
    {
        errno = EAGAIN;
        return -1;
    }
    if (touch_read == 0)                /* as if just put down */
        due = now_ns / TOUCH_NS * TOUCH_NS;
    touch_read = due;
    step = due / TOUCH_NS % 200;
    memset(e, 0, 3 * sizeof(*e));
    for (int i = 0; i < 3; i++)
    {
        e[i].input_event_sec = due / 1000000000;
        e[i].input_event_usec = due / 1000 % 1000000;
    }
    e[0].type = e[1].type = EV_ABS;
    e[0].code = ABS_MT_POSITION_X;
    e[0].value = 100 + (step < 100 ? step : 200 - step);
    e[1].code = ABS_MT_POSITION_Y;
    e[1].value = 300 + (step < 100 ? step : 200 - step) * 2;
    e[2].type = EV_SYN;
    e[2].code = SYN_REPORT;
    return 3 * sizeof(*e);
}

int __wrap_clock_gettime(clockid_t id, struct timespec *ts)
{
    (void)id;
    now_ns += 2000;
    ts->tv_sec = now_ns / 1000000000;
    ts->tv_nsec = now_ns % 1000000000;
    return 0;
}

int __wrap_nanosleep(const struct timespec *t, struct timespec *left)
{
    (void)left;
    now_ns += t->tv_sec * 1000000000ull + t->tv_nsec + 60000;
    return 0;
}

/* The driver's copy (firmware/asm/lcd-as-memframe.c), and its fault. */
void lcd_copy_buffer_rect(fb_data *dst, const fb_data *src, int w, int h)
{
    if (h > 1)
        h = MAX(1, h - fault.lose_rows);
    for (; h > 0; h--, dst += W, src += W)
        memcpy(dst, src, w * sizeof(fb_data));
}

/* --- the rest of Rockbox ------------------------------------------------ */

volatile long current_tick;
struct user_settings global_settings;
const char rbversion[] = "harness";
static fb_data frame[W * H];
static struct viewport default_vp;
struct viewport *lcd_current_viewport = &default_vp;
static bool active;
static char out_dir[16];

static void *addr(int x, int y)
{
    return lcd_current_viewport->buffer->fb_ptr + y * W + x;
}

struct frame_buffer_t lcd_framebuffer_default =
    { { .fb_ptr = frame }, addr, W, W * H };

unsigned sleep(unsigned t) { now_ns += t * 10000000ull; current_tick += t; return 0; }
void yield(void) { now_ns += 3000; }
unsigned int thread_self(void) { return 7; }
bool lcd_active(void) { return active; }
void lcd_set_active(bool on) { active = on; }
void send_event(unsigned short id, void *data) { (void)id; (void)data; }
void panicf(const char *fmt, ...) { printf("panic: %s\n", fmt); exit(2); }
void backlight_on(void) { }
void backlight_set_timeout(int v) { (void)v; }
void backlight_set_timeout_plugged(int v) { (void)v; }
void backlight_hw_on(void) { lcd_enable(true); }
void backlight_hw_off(void) { lcd_enable(false); }
void backlight_hw_brightness(int v) { (void)v; }
void reset_poweroff_timer(void) { }
int audio_status(void) { return 0; }

static int cable_in;                    /* polls until USB is plugged in */
static long posted;
long button_get(bool block)
{
    (void)block;
    return cable_in && !--cable_in ? SYS_USB_CONNECTED : 0;
}
intptr_t button_get_data(void) { return 0; }
void button_queue_post(long id, intptr_t data) { (void)data; posted = id; }
void lcd_scroll_stop(void) { }
void lcd_set_drawmode(int m) { lcd_current_viewport->drawmode = m; }
void lcd_set_foreground(unsigned c) { lcd_current_viewport->fg_pattern = c; }
void lcd_set_background(unsigned c) { lcd_current_viewport->bg_pattern = c; }
void lcd_setfont(int f) { lcd_current_viewport->font = f; }

struct viewport *lcd_set_viewport(struct viewport *vp)
{
    struct viewport *old = lcd_current_viewport;
    lcd_current_viewport = vp ? vp : &default_vp;
    lcd_current_viewport->buffer = lcd_current_viewport->buffer ?
        lcd_current_viewport->buffer : &lcd_framebuffer_default;
    return old;
}

void lcd_fillrect(int x, int y, int w, int h)
{
    for (int j = MAX(0, y); j < MIN(H, y + h); j++)
        for (int i = MAX(0, x); i < MIN(W, x + w); i++)
            *FBADDR(i, j) = lcd_current_viewport->fg_pattern;
}

void lcd_drawrect(int x, int y, int w, int h) { lcd_fillrect(x, y, w, h); }
void lcd_drawline(int a, int b, int c, int d) { lcd_fillrect(a, b, c - a, d - b); }
void lcd_clear_display(void) { memset(frame, 0, sizeof(frame)); }
void lcd_bitmap_part(const fb_data *s, int sx, int sy, int st, int x, int y,
                     int w, int h)
{ (void)s; (void)sx; (void)sy; (void)st; lcd_fillrect(x, y, w, h); }
void lcd_putsxy(int x, int y, const unsigned char *s)
{ lcd_fillrect(x, y, 16 * strlen((const char *)s), 24); }
int lcd_getstringsize(const unsigned char *s, int *w, int *h)
{ *w = 16 * strlen((const char *)s); *h = 24; return 1; }

void splashf(int ticks, const char *fmt, ...)
{
    (void)fmt;
    lcd_fillrect(100, 380, 280, 40);
    lcd_update_rect(100, 380, 280, 40);
    sleep(ticks);
}

void *plugin_get_buffer(size_t *size)
{
    static char buf[PLUGIN_BUFFER_SIZE + 3];
    *size = PLUGIN_BUFFER_SIZE;
    return buf + 3;                     /* nothing promises alignment */
}

/* What the user picks, one list after another. */
static const int *picks;

void simplelist_info_init(struct simplelist_info *info, char *title, int count,
                          void *data)
{
    memset(info, 0, sizeof(*info));
    info->title = title;
    info->count = count;
    info->callback_data = data;
}

bool simplelist_show_list(struct simplelist_info *info)
{
    info->selection = *picks++;
    return false;
}

int app_mkdir(const char *path) { (void)path; return mkdir(out_dir, 0777); }
int app_creat(const char *path, mode_t mode) { return creat(path, mode); }
char *create_numbered_filename(char *buf, const char *path, const char *prefix,
                               const char *suffix, int digits)
{
    (void)path; (void)digits;
    sprintf(buf, "%s/%s01%s", out_dir, prefix, suffix);
    return buf;
}

/* --- the tests ---------------------------------------------------------- */

static int failed, checks;
static char text[1 << 20];

static void run(const char *name, const int *choices, const char *file)
{
    char path[64], keep[64];
    FILE *f;
    size_t n;

    picks = choices;
    display_bench();
    snprintf(path, sizeof(path), "%s/%s_01.txt", out_dir, file);
    f = fopen(path, "r");
    n = f ? fread(text, 1, sizeof(text) - 1, f) : 0;
    text[n] = '\0';
    if (f)
        fclose(f);
    snprintf(keep, sizeof(keep), "out/%s.txt", name);
    rename(path, keep);
    printf("%s\n", name);
}

static void check(const char *what, bool ok)
{
    checks++;
    if (!ok)
    {
        failed++;
        printf("  FAILED: %s\n", what);
    }
}

#define HAS(s)  check("has \"" s "\"", strstr(text, s) != NULL)
#define HASNT(s) check("does not have \"" s "\"", strstr(text, s) == NULL)

static void panel(void)
{
    memset(&fault, 0, sizeof(fault));
    fault.period_us = 16129;            /* 62 Hz, as the R1's mode says */
    if (lcd_active())
        lcd_shutdown();
    memset(&var, 0, sizeof(var));
    var.xres = var.xres_virtual = W;
    var.yres = var.yres_virtual = H;
    var.bits_per_pixel = 16;
    lcd_set_active(false);
    lcd_init_device();
    lcd_set_viewport(NULL);
}

static const int measure[] = { 0, -1 };

static void case_good(void)
{
    run("good", measure, "measure");
    HAS("RESULT refresh 620");
    HAS("RESULT vblanks a frame: pan 0.0, wait+pan 1.0, pan+wait 1.0");
    HAS("RESULT pan returns at once");
    HAS("RESULT planes: 0 wrong in 160 steps");
    HAS("whole planes in memory: 2, in use: 2");
    HAS("three planes: refused");
    HASNT("CHANGED THE MODE");
    HASNT("DIFFERENT");
    HASNT("WRONG");
    HAS("\nEND\n");
    check("the driver has both planes back", lcd_doublebuf_enabled());
}

static void case_pan_waits(void)
{
    fault.period_us = 20000;
    fault.pan_waits = true;
    run("pan that waits", measure, "measure");
    HAS("RESULT refresh 500");
    HAS("RESULT vblanks a frame: pan 1.0, wait+pan 2.0, pan+wait 2.0");
    HAS("RESULT pan waits for a vblank itself");
    HAS("RESULT planes: 0 wrong in 160 steps");
}

static void case_no_vsync(void)
{
    fault.no_vsync = true;
    run("no vsync ioctl", measure, "measure");
    HAS("RESULT the vsync wait does not wait");
    HAS("RESULT planes: 0 wrong in 160 steps");
    HAS("\nEND\n");
}

static void case_probe_bites(void)
{
    fault.probe_bites = true;
    run("probe that sets the mode", measure, "measure");
    HAS("ASKING CHANGED THE MODE, put back: yes");
    check("the mode is back", var.yres_virtual == 2 * H);
}

static void case_loses_row(void)
{
    fault.lose_rows = 1;
    run("driver that loses a row", measure, "measure");
    HAS("WRONG after step");
    HASNT("RESULT planes: 0 wrong");
}

static void case_stale_plane(void)
{
    fault.stale_plane = true;
    run("plane that is written behind our back", measure, "measure");
    HAS("WRONG after step");
}

static void case_cable(void)
{
    cable_in = 5;
    run("cable plugged in", measure, "measure");
    HAS("\nSTOPPED\n");
    HASNT("\nEND\n");
    check("the cable is passed on", posted == (long)SYS_USB_CONNECTED);
}

static void case_eyes(void)
{
    static const int eyes[] = { 1, 0, 1, 3, 2, 0, 0, 0, 0, 0, 0, 0, 0, -1 };

    run("eyes", eyes, "eyes");
    HAS("tear.wait+pan: Yes");
    HAS("tear.on purpose: No");
    HAS("tear.pan: Not sure");
    HAS("edges: Yes");
    HAS("event clock monotonic");
    HAS("axis 35: 0 to 479");
    HAS("between samples: us min 8000 p50 8000");
    HAS("\nEND\n");
}

static void case_trace(void)
{
    static const int trace_on[] = { 2, -1 };

    picks = trace_on;
    display_bench();
    for (int i = 0; i < 100; i++)
    {
        lcd_update_rect(10, 10, 40, 40);
        sleep(2);
    }
    lcd_update();
    run("trace", trace_on, "trace");
    HAS("under 2 % of the screen");
    HAS("full of the screen");
    HAS("7,10,10,40,40,");
    HAS("7,0,0,480,800,768000,");
}

/* Each on a panel, and in a process, of its own. */
static void (* const cases[])(void) =
{
    case_good,
    case_pan_waits,
    case_no_vsync,
    case_probe_bites,
    case_loses_row,
    case_stale_plane,
    case_cable,
    case_eyes,
    case_trace,
};

int main(void)
{
    int bad = 0, status;

    mkdir("out", 0777);
    for (unsigned i = 0; i < ARRAYLEN(cases); i++)
        if (fork() == 0)
        {
            snprintf(out_dir, sizeof(out_dir), "out/%u", i);
            mkdir(out_dir, 0777);
            panel();
            cases[i]();
            printf("  %d checks, %d failed\n", checks, failed);
            return failed != 0;
        }
    while (wait(&status) > 0)
        bad += status != 0;
    printf("%d cases, %d failed\n", (int)ARRAYLEN(cases), bad);
    return bad != 0;
}
