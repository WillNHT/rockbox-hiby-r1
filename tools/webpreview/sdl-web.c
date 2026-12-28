/* SDL for the web preview: see shim/SDL.h for what this is for.
 *
 * A web page has one thread and may not block it, and the simulator is
 * written as a dozen threads that do little else. So every SDL thread is
 * an Emscripten fiber, everything that can block switches back to the
 * scheduler here, and the page calls web_slice() to run whatever is due. */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <poll.h>
#include <pthread.h>
#include <sys/time.h>
#include <sys/sysinfo.h>
#include <emscripten.h>
#include <emscripten/fiber.h>
#include "config.h"
#include "sim-ui-defines.h"
#include <SDL.h>

/* The skin parser and the JPEG decoder are the deep ones, on "main". */
#define MAIN_STACK   (1024*1024)
#define THREAD_STACK (256*1024)
#define FIBER_STACK  (128*1024)   /* where Asyncify keeps the switched out */

/* --- time --- */

/* Under a script the clock is ours: it jumps to whatever is due next
 * when everything sleeps, so a run is as fast as it computes and lands on
 * the same frame every time. It creeps while things run, or a loop that
 * polls the clock would never see it move. */
static bool virtual_time;
static double virtual_now;
/* The simulated battery's clock (cc): it only runs in a scripted run, which
 * has the simulator's screenshots to match. */
volatile long web_battery_tick;
static double time_base;

static double now_ms(void)
{
    return virtual_time ? virtual_now : emscripten_get_now() - time_base;
}

Uint32 SDL_GetTicks(void)
{
    return (Uint32)now_ms();
}

/* --- fibers --- */

#define FOREVER 1e18

struct SDL_Thread
{
    emscripten_fiber_t fiber;
    void *stack, *astack;
    int (*fn)(void *);
    void *data;
    bool runnable, woken, done;
    double wake;               /* FOREVER: only by a wake() */
    const void *waiting_on;
    struct SDL_Thread *next;
};

static struct SDL_Thread *threads;    /* in creation order */
static struct SDL_Thread *current, *main_thread;
static emscripten_fiber_t scheduler;
static char scheduler_astack[16*1024];
static double slice_end, timers_due = FOREVER;

EM_JS(void, web_js_off, (void), { if (Module.onOff) Module.onOff(); });
EM_JS(void, web_js_audio, (const void *pcm, int frames, int rate), {
    if (Module.onAudio) Module.onAudio(pcm, frames, rate);
});

static void to_scheduler(void)
{
    emscripten_fiber_swap(&current->fiber, &scheduler);
}

void web_thread_exit(void)
{
    current->done = true;
    if (current == main_thread)
        web_js_off();
    to_scheduler();
    abort();
}

static void fiber_main(void *arg)
{
    struct SDL_Thread *t = arg;
    t->fn(t->data);
    web_thread_exit();
}

static SDL_Thread *thread_new(int (*fn)(void *), void *data, size_t stack)
{
    struct SDL_Thread *t = calloc(1, sizeof(*t)), **p;
    t->fn = fn;
    t->data = data;
    /* the compiler counts on 16, and malloc() gives 8 */
    t->stack = aligned_alloc(16, stack);
    t->astack = malloc(FIBER_STACK);
    t->runnable = true;
    emscripten_fiber_init(&t->fiber, fiber_main, t, t->stack, stack,
                          t->astack, FIBER_STACK);
    for (p = &threads; *p; p = &(*p)->next);
    *p = t;
    return t;
}

SDL_Thread *SDL_CreateThread(int (*fn)(void *), const char *name, void *data)
{
    (void)name;
    return thread_new(fn, data, THREAD_STACK);
}

/* False when the time ran out first. */
static bool wait_on(const void *obj, double ms)
{
    current->runnable = false;
    current->woken = false;
    current->waiting_on = obj;
    current->wake = ms >= FOREVER ? FOREVER : now_ms() + ms;
    to_scheduler();
    current->waiting_on = NULL;
    return current->woken;
}

static struct SDL_Thread *wake_one(const void *obj)
{
    struct SDL_Thread *t;
    for (t = threads; t; t = t->next)
        if (!t->done && !t->runnable && t->waiting_on == obj)
        {
            t->runnable = t->woken = true;
            t->waiting_on = NULL;
            return t;
        }
    return NULL;
}

/* A thread that never sleeps still has to let the tick and the page in,
 * as a preemptive host would. Called where such a loop has to pass. */
static void let_others_in(void)
{
    static unsigned calls;
    if (virtual_time)
        virtual_now += 0.001;
    else if (++calls & 15)
        return;
    double now = now_ms();
    if (now >= slice_end || now >= timers_due)
        to_scheduler();
}

/* An animation may wait for the tick by drawing, and have nothing to draw. */
void __real_lcd_update_rect(int x, int y, int width, int height);
void __wrap_lcd_update_rect(int x, int y, int width, int height)
{
    let_others_in();
    __real_lcd_update_rect(x, y, width, height);
}

EMSCRIPTEN_KEEPALIVE void web_slice(double ms)
{
    struct SDL_Thread *t, **p;

    emscripten_fiber_init_from_current_context(&scheduler, scheduler_astack,
                                               sizeof(scheduler_astack));
    slice_end = now_ms() + ms;
    for (;;)
    {
        bool ran = false;
        double next = FOREVER;

        for (t = threads; t; t = t->next)
        {
            if (t->done)
                continue;
            if (!t->runnable && t->wake <= now_ms())
                t->runnable = true;
            if (!t->runnable)
            {
                if (t->wake < next)
                    next = t->wake;
                continue;
            }
            ran = true;
            current = t;
            emscripten_fiber_swap(&scheduler, &t->fiber);
            /* the timers come first in the list, and first when due */
            if (now_ms() >= timers_due)
                break;
        }
        for (p = &threads; (t = *p); )
        {
            if (t->done && t->stack)
            {
                free(t->stack);
                free(t->astack);
                t->stack = NULL;
                wake_one(t);
            }
            p = &t->next;
        }
        if (main_thread->done || now_ms() >= slice_end)
            break;
        if (!ran)
        {
            if (!virtual_time || next >= FOREVER)
                break;
            virtual_now = next < slice_end ? next : slice_end;
            web_battery_tick = virtual_now / 10;
        }
    }
}

EMSCRIPTEN_KEEPALIVE double web_now(void) { return now_ms(); }

/* The page was out of sight this long, and that time never was. */
EMSCRIPTEN_KEEPALIVE void web_skip(double ms) { time_base += ms; }

/* How long the page may leave us alone, in ms. */
EMSCRIPTEN_KEEPALIVE double web_idle(void)
{
    struct SDL_Thread *t;
    double next = FOREVER;
    for (t = threads; t; t = t->next)
    {
        if (t->done)
            continue;
        if (t->runnable)
            return 0;
        if (t->wake < next)
            next = t->wake;
    }
    next -= now_ms();
    return next < 0 ? 0 : next;
}

void SDL_WaitThread(SDL_Thread *t, int *status)
{
    struct SDL_Thread **p;
    if (status)
        *status = 0;
    if (!t)
        return;
    while (!t->done || t->stack)
        wait_on(t, FOREVER);
    for (p = &threads; *p; p = &(*p)->next)
        if (*p == t)
        {
            *p = t->next;
            free(t);
            break;
        }
}

void SDL_Delay(Uint32 ms)
{
    wait_on(NULL, ms);
}

int usleep(useconds_t us)
{
    wait_on(NULL, us / 1000.0);
    return 0;
}

/* No descriptor here ever has news; what is left is the timeout. */
int poll(struct pollfd *fds, nfds_t n, int ms)
{
    (void)fds; (void)n;
    wait_on(NULL, ms < 0 ? FOREVER : ms);
    return 0;
}

int web_pthread_create(pthread_t *t, const pthread_attr_t *attr,
                       void *(*fn)(void *), void *arg)
{
    (void)attr;
    *t = (pthread_t)thread_new((int (*)(void *))fn, arg, THREAD_STACK);
    return 0;
}

/* --- locks --- */

struct SDL_mutex { struct SDL_Thread *owner; int count, waiting; };
struct SDL_sem   { Uint32 value; };
struct SDL_cond  { int unused; };

SDL_mutex *SDL_CreateMutex(void) { return calloc(1, sizeof(SDL_mutex)); }
void SDL_DestroyMutex(SDL_mutex *m) { free(m); }

int SDL_LockMutex(SDL_mutex *m)
{
    if (!m)                 /* set_irq_level(), before tick_start() */
        return -1;
    let_others_in();
    if (m->owner && m->owner != current)
    {
        /* handed to us by the unlock, so nobody barges in: a yield is an
         * unlock and a lock, and it has to go round */
        m->waiting++;
        while (m->owner != current)
            wait_on(m, FOREVER);
        return 0;
    }
    m->owner = current;
    m->count++;
    return 0;
}

int SDL_UnlockMutex(SDL_mutex *m)
{
    if (!m || m->owner != current || --m->count > 0)
        return 0;
    m->owner = NULL;
    if (m->waiting > 0 && (m->owner = wake_one(m)))
    {
        m->waiting--;
        m->count = 1;
    }
    return 0;
}

SDL_sem *SDL_CreateSemaphore(Uint32 value)
{
    SDL_sem *s = calloc(1, sizeof(*s));
    s->value = value;
    return s;
}
void SDL_DestroySemaphore(SDL_sem *s) { free(s); }
Uint32 SDL_SemValue(SDL_sem *s) { return s->value; }

int SDL_SemTryWait(SDL_sem *s)
{
    if (!s->value)
        return SDL_MUTEX_TIMEDOUT;
    s->value--;
    return 0;
}

int SDL_SemWait(SDL_sem *s)
{
    while (SDL_SemTryWait(s) != 0)
        wait_on(s, FOREVER);
    return 0;
}

int SDL_SemWaitTimeout(SDL_sem *s, Uint32 ms)
{
    if (SDL_SemTryWait(s) == 0)
        return 0;
    wait_on(s, ms);
    return SDL_SemTryWait(s);
}

int SDL_SemPost(SDL_sem *s)
{
    s->value++;
    wake_one(s);
    return 0;
}

SDL_cond *SDL_CreateCond(void) { return calloc(1, sizeof(SDL_cond)); }
void SDL_DestroyCond(SDL_cond *c) { free(c); }
int SDL_CondSignal(SDL_cond *c) { wake_one(c); return 0; }
int SDL_CondBroadcast(SDL_cond *c) { while (wake_one(c)); return 0; }
int SDL_CondWait(SDL_cond *c, SDL_mutex *m)
{
    SDL_UnlockMutex(m);
    wait_on(c, FOREVER);
    return SDL_LockMutex(m);
}

/* --- timers: one thread, first in the list --- */

static struct { SDL_TimerCallback cb; void *param; double due; Uint32 ms; } timers[8];

static int timer_main(void *arg)
{
    (void)arg;
    for (;;)
    {
        double next = FOREVER;
        int i;
        for (i = 0; i < 8; i++)
        {
            if (!timers[i].cb)
                continue;
            if (now_ms() >= timers[i].due)
            {
                timers_due = FOREVER;     /* being seen to */
                timers[i].ms = timers[i].cb(timers[i].ms, timers[i].param);
                /* from when it was due, so that it does not drift */
                timers[i].due += timers[i].ms;
                if (timers[i].due < now_ms())
                    timers[i].due = now_ms();
            }
            if (timers[i].due < next)
                next = timers[i].due;
        }
        timers_due = next;
        wait_on(timers, next >= FOREVER ? FOREVER : next - now_ms());
    }
    return 0;
}

SDL_TimerID SDL_AddTimer(Uint32 ms, SDL_TimerCallback cb, void *param)
{
    int i;
    for (i = 0; i < 8; i++)
        if (!timers[i].cb)
        {
            timers[i].cb = cb;
            timers[i].param = param;
            timers[i].ms = ms;
            timers[i].due = now_ms() + ms;
            wake_one(timers);
            return i + 1;
        }
    return 0;
}

int SDL_RemoveTimer(SDL_TimerID id)
{
    if (id > 0)
        timers[id - 1].cb = NULL;
    return 1;
}

/* --- video --- */

static SDL_PixelFormat rgb565 = { NULL, 16 };
static Uint32 screen[LCD_WIDTH * LCD_HEIGHT];   /* RGBA, for ImageData */
static int dirty_top = LCD_HEIGHT, dirty_bottom;
static Uint8 lit = 255;                         /* the backlight */

EMSCRIPTEN_KEEPALIVE Uint32 *web_screen(void) { return screen; }

/* The rows drawn since the last call, top << 16 | bottom; 0 for none. */
EMSCRIPTEN_KEEPALIVE int web_dirty(void)
{
    int r = dirty_bottom > dirty_top ? dirty_top << 16 | dirty_bottom : 0;
    dirty_top = LCD_HEIGHT;
    dirty_bottom = 0;
    return r;
}

SDL_Surface *SDL_CreateRGBSurfaceFrom(void *pixels, int w, int h, int depth,
                                      int pitch, Uint32 r, Uint32 g, Uint32 b,
                                      Uint32 a)
{
    SDL_Surface *s = calloc(1, sizeof(*s));
    (void)depth; (void)r; (void)g; (void)b; (void)a;
    s->format = &rgb565;
    s->w = w;
    s->h = h;
    s->pitch = pitch;
    s->pixels = pixels;
    s->alpha = 255;
    return s;
}

SDL_Surface *SDL_CreateRGBSurface(Uint32 flags, int w, int h, int depth,
                                  Uint32 r, Uint32 g, Uint32 b, Uint32 a)
{
    SDL_Surface *s = SDL_CreateRGBSurfaceFrom(calloc(h, w * 2), w, h, depth,
                                              w * 2, r, g, b, a);
    (void)flags;
    s->owned = 1;
    return s;
}

void SDL_FreeSurface(SDL_Surface *s)
{
    if (s && s->owned)
        free(s->pixels);
    free(s);
}

/* The picture of the player round the screen. The page draws its own, but
 * the simulator has to think it has one: sim_ctrl.c places its touches
 * by it. */
SDL_Surface *SDL_LoadBMP(const char *file)
{
    (void)file;
    return SDL_CreateRGBSurface(0, 1, 1, 16, 0, 0, 0, 0);
}
SDL_Surface *SDL_ConvertSurface(SDL_Surface *s, const SDL_PixelFormat *f,
                                Uint32 flags)
{ (void)s; (void)f; (void)flags; return NULL; }

int SDL_FillRect(SDL_Surface *s, const SDL_Rect *r, Uint32 colour)
{
    /* only ever used to clear the lot */
    (void)r;
    memset(s->pixels, colour, s->h * s->pitch);
    return 0;
}

/* The backlight is the alpha of the LCD surface over black. */
int SDL_BlitSurface(SDL_Surface *src, const SDL_Rect *sr, SDL_Surface *dst,
                    SDL_Rect *dr)
{
    int dx = dr ? dr->x : 0, dy = dr ? dr->y : 0, x, y;
    for (y = 0; y < sr->h; y++)
    {
        const Uint16 *s = (Uint16 *)((char *)src->pixels +
                                     (sr->y + y) * src->pitch) + sr->x;
        Uint16 *d = (Uint16 *)((char *)dst->pixels +
                               (dy + y) * dst->pitch) + dx;
        if (src->alpha == 255)
        {
            memcpy(d, s, sr->w * 2);
            continue;
        }
        for (x = 0; x < sr->w; x++)
            d[x] = ((s[x] >> 11) * src->alpha / 255) << 11 |
                   ((s[x] >> 5 & 63) * src->alpha / 255) << 5 |
                   ((s[x] & 31) * src->alpha / 255);
    }
    return 0;
}

EMSCRIPTEN_KEEPALIVE int web_lit(void) { return lit; }
int SDL_SetSurfaceAlphaMod(SDL_Surface *s, Uint8 a)
{
    s->alpha = lit = a;
    return 0;
}
int SDL_GetSurfaceAlphaMod(SDL_Surface *s, Uint8 *a) { *a = s->alpha; return 0; }
int SDL_SetSurfaceBlendMode(SDL_Surface *s, int m) { (void)s; (void)m; return 0; }
int SDL_SetPaletteColors(SDL_Palette *p, const SDL_Color *c, int f, int n)
{ (void)p; (void)c; (void)f; (void)n; return 0; }
Uint32 SDL_MasksToPixelFormatEnum(int bpp, Uint32 r, Uint32 g, Uint32 b, Uint32 a)
{ (void)r; (void)g; (void)b; (void)a; return bpp; }

int SDL_UpdateTexture(SDL_Texture *t, const SDL_Rect *r, const void *pixels,
                      int pitch)
{
    int x, y, x0 = r->x - UI_LCD_POSX, y0 = r->y - UI_LCD_POSY;
    (void)t;
    for (y = 0; y < r->h; y++)
    {
        const Uint16 *s = (const Uint16 *)((const char *)pixels + y * pitch);
        Uint32 *d = screen + (y0 + y) * LCD_WIDTH + x0;
        for (x = 0; x < r->w; x++)
        {
            Uint32 c = s[x], rr = c >> 11, g = c >> 5 & 63, b = c & 31;
            d[x] = 0xff000000 | (b << 3 | b >> 2) << 16 |
                   (g << 2 | g >> 4) << 8 | (rr << 3 | rr >> 2);
        }
    }
    if (y0 < dirty_top)
        dirty_top = y0;
    if (y0 + r->h > dirty_bottom)
        dirty_bottom = y0 + r->h;
    return 0;
}

/* The window is the page's. */
#define A_POINTER(type) ((type *)&rgb565)
SDL_Window *SDL_CreateWindow(const char *t, int x, int y, int w, int h, Uint32 f)
{ (void)t; (void)x; (void)y; (void)w; (void)h; (void)f; return A_POINTER(SDL_Window); }
Uint32 SDL_GetWindowFlags(SDL_Window *w) { (void)w; return 0; }
void SDL_GetWindowSize(SDL_Window *win, int *w, int *h)
{ (void)win; if (w) *w = UI_WIDTH; if (h) *h = UI_HEIGHT; }
void SDL_SetWindowSize(SDL_Window *win, int w, int h) { (void)win; (void)w; (void)h; }
void SDL_GetWindowPosition(SDL_Window *w, int *x, int *y) { (void)w; *x = *y = 0; }
void SDL_SetWindowPosition(SDL_Window *w, int x, int y) { (void)w; (void)x; (void)y; }
SDL_Renderer *SDL_CreateRenderer(SDL_Window *w, int i, Uint32 f)
{ (void)w; (void)i; (void)f; return A_POINTER(SDL_Renderer); }
void SDL_RenderGetLogicalSize(SDL_Renderer *r, int *w, int *h)
{ (void)r; *w = UI_WIDTH; *h = UI_HEIGHT; }
int SDL_RenderSetLogicalSize(SDL_Renderer *r, int w, int h)
{ (void)r; (void)w; (void)h; return 0; }
int SDL_RenderClear(SDL_Renderer *r) { (void)r; return 0; }
int SDL_RenderCopy(SDL_Renderer *r, SDL_Texture *t, const SDL_Rect *s,
                   const SDL_Rect *d)
{ (void)r; (void)t; (void)s; (void)d; return 0; }
/* Every present waits for the panel, as lcd-linuxfb.c does with
 * FBIO_WAITFORVSYNC: a transition paints one frame a refresh, not as many
 * as it can compute. */
#define VSYNC_MS (1000.0 / 60)
void SDL_RenderPresent(SDL_Renderer *r)
{
    double now = now_ms();
    (void)r;
    wait_on(NULL, VSYNC_MS - (now - (long)(now / VSYNC_MS) * VSYNC_MS));
}
SDL_Texture *SDL_CreateTexture(SDL_Renderer *r, Uint32 f, int a, int w, int h)
{ (void)r; (void)f; (void)a; (void)w; (void)h; return A_POINTER(SDL_Texture); }
void SDL_DestroyTexture(SDL_Texture *t) { (void)t; }
int SDL_SetHint(const char *n, const char *v) { (void)n; (void)v; return 1; }
const char *SDL_GetHint(const char *n) { (void)n; return "best"; }
SDL_Cursor *SDL_CreateSystemCursor(int id) { (void)id; return NULL; }
void SDL_SetCursor(SDL_Cursor *c) { (void)c; }
void SDL_FreeCursor(SDL_Cursor *c) { (void)c; }
int SDL_ShowSimpleMessageBox(Uint32 f, const char *t, const char *m, SDL_Window *w)
{ (void)f; (void)t; (void)m; (void)w; return 0; }

/* --- events --- */

#define MAX_EVENTS 256
static SDL_Event events[MAX_EVENTS];
static unsigned ev_head, ev_tail;

int SDL_PushEvent(SDL_Event *ev)
{
    if (ev_head - ev_tail == MAX_EVENTS)
        return 0;
    events[ev_head % MAX_EVENTS] = *ev;
    events[ev_head++ % MAX_EVENTS].window.timestamp = SDL_GetTicks();
    wake_one(events);
    return 1;
}

int SDL_WaitEvent(SDL_Event *ev)
{
    while (ev_head == ev_tail)
        wait_on(events, FOREVER);
    *ev = events[ev_tail++ % MAX_EVENTS];
    return 1;
}

void SDL_PumpEvents(void) { }
const char *SDL_GetKeyName(SDL_Keycode k) { (void)k; return ""; }
int SDL_GetScancodeFromKey(SDL_Keycode k) { (void)k; return 0; }

/* From the page: 0 down, 1 move, 2 up, in LCD coordinates. */
EMSCRIPTEN_KEEPALIVE void web_touch(int what, int x, int y)
{
    SDL_Event ev = { 0 };
    x += UI_LCD_POSX;
    y += UI_LCD_POSY;
    if (what == 1)
    {
        ev.motion.type = SDL_MOUSEMOTION;
        ev.motion.state = SDL_BUTTON(SDL_BUTTON_LEFT);
        ev.motion.x = x;
        ev.motion.y = y;
    }
    else
    {
        ev.button.type = what ? SDL_MOUSEBUTTONUP : SDL_MOUSEBUTTONDOWN;
        ev.button.button = SDL_BUTTON_LEFT;
        ev.button.state = what ? SDL_RELEASED : SDL_PRESSED;
        ev.button.clicks = 1;
        ev.button.x = x;
        ev.button.y = y;
    }
    SDL_PushEvent(&ev);
}

/* The player's keys, by the names and mapping of sim_ctrl.c. */
EMSCRIPTEN_KEEPALIVE void web_key(const char *name, int down)
{
    static const struct { const char *name; SDL_Keycode sym; } keys[] = {
        { "power", SDLK_RETURN }, { "volup", SDLK_UP }, { "voldown", SDLK_DOWN },
        { "play", SDLK_LEFT }, { "next", SDLK_RIGHT }, { "usb", SDLK_c },
    };
    SDL_Event ev = { 0 };
    unsigned i;
    for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
        if (!strcmp(name, keys[i].name))
        {
            ev.key.type = down ? SDL_KEYDOWN : SDL_KEYUP;
            ev.key.state = down ? SDL_PRESSED : SDL_RELEASED;
            ev.key.keysym.sym = keys[i].sym;
            SDL_PushEvent(&ev);
        }
}

/* Closing the simulator's window: a clean shutdown. */
EMSCRIPTEN_KEEPALIVE void web_quit(void)
{
    SDL_Event ev = { SDL_QUIT };
    SDL_PushEvent(&ev);
}

/* --- audio --- */

/* Buffered ahead of what is heard, enough to ride out a busy page. */
#define AUDIO_AHEAD_MS 120

static SDL_AudioSpec audio;
static bool audio_playing;

static int audio_main(void *arg)
{
    static Uint8 buf[4 * 8192];
    double until = 0;           /* what has been handed over lasts to here */
    (void)arg;
    for (;;)
    {
        if (!audio_playing)
        {
            wait_on(&audio, FOREVER);
            continue;
        }
        double now = now_ms();
        if (until < now)
            until = now;
        if (until - now > AUDIO_AHEAD_MS)
        {
            wait_on(NULL, until - now - AUDIO_AHEAD_MS);
            continue;
        }
        int frames = audio.samples, rate = audio.freq;
        memset(buf, 0, frames * 4);
        audio.callback(audio.userdata, buf, frames * 4);
        if (virtual_time)
        {
            /* SDL's dummy driver, which the golden images were made with:
             * it waits a buffer out after the callback, however long that
             * took. */
            wait_on(NULL, frames * 1000 / rate);
            continue;
        }
        web_js_audio(buf, frames, rate);
        until += frames * 1000.0 / rate;
        wait_on(NULL, 0);
    }
    return 0;
}

SDL_AudioDeviceID SDL_OpenAudioDevice(const char *dev, int capture,
                                      const SDL_AudioSpec *want,
                                      SDL_AudioSpec *got, int changes)
{
    (void)dev; (void)capture; (void)changes;
    audio = *want;
    if (audio.samples > 8192)
        audio.samples = 8192;
    *got = audio;
    return 1;
}
void SDL_CloseAudioDevice(SDL_AudioDeviceID d) { (void)d; audio_playing = false; }
void SDL_PauseAudioDevice(SDL_AudioDeviceID d, int pause)
{
    (void)d;
    audio_playing = !pause;
    wake_one(&audio);
}
int SDL_BuildAudioCVT(SDL_AudioCVT *c, Uint16 sf, Uint8 sc, int sr, Uint16 df,
                      Uint8 dc, int dr)
{
    (void)sf; (void)sc; (void)sr; (void)df; (void)dc; (void)dr;
    memset(c, 0, sizeof(*c));
    c->len_ratio = c->len_mult = 1;
    return 0;
}
int SDL_ConvertAudio(SDL_AudioCVT *c) { (void)c; return 0; }
int SDL_GetNumAudioDrivers(void) { return 1; }
const char *SDL_GetAudioDriver(int i) { (void)i; return "web"; }
const char *SDL_GetCurrentAudioDriver(void) { return "web"; }
int SDL_GetNumAudioDevices(int capture) { (void)capture; return 0; }
const char *SDL_GetAudioDeviceName(int i, int c) { (void)i; (void)c; return ""; }

/* --- the rest --- */

void SDL_GetVersion(SDL_version *v) { SDL_VERSION(v); }
int SDL_InitSubSystem(Uint32 flags) { (void)flags; return 0; }
void SDL_Quit(void) { }
const char *SDL_GetError(void) { return ""; }

/* Emscripten's libc leaves these out. */
int settimeofday(const struct timeval *tv, const struct timezone *tz)
{ (void)tv; (void)tz; return -1; }
int sysinfo(struct sysinfo *info) { (void)info; return -1; }

extern int main(int argc, char *argv[]);

static int main_main(void *arg)
{
    static char *argv[] = { "rockboxui", NULL };
    (void)arg;
    return main(1, argv);
}

/* scripted: under the virtual clock, for a run nobody is watching */
EMSCRIPTEN_KEEPALIVE void web_boot(int scripted)
{
    virtual_time = scripted;
    time_base = emscripten_get_now();
    thread_new(timer_main, NULL, THREAD_STACK);
    main_thread = thread_new(main_main, NULL, MAIN_STACK);
    thread_new(audio_main, NULL, THREAD_STACK);
}
