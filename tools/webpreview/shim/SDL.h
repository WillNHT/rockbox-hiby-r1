/* The part of SDL 2 the simulator uses, for the web preview.
 *
 * The simulator's own sources (firmware/target/hosted/sdl, uisimulator)
 * compile against this unchanged. sdl-web.c implements it: threads are
 * fibers, the window is a pixel buffer the page copies to a canvas, audio
 * is a queue the page may or may not play. Values match SDL's. */
#ifndef WEB_SDL_H
#define WEB_SDL_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>      /* as SDL_stdinc.h does, and it is relied on */
#include <sys/types.h>

typedef uint8_t  Uint8;
typedef uint16_t Uint16;
typedef uint32_t Uint32;
typedef int32_t  Sint32;

#define SDL_MAJOR_VERSION 2
#define SDL_MINOR_VERSION 0
#define SDL_PATCHLEVEL    0
typedef struct { Uint8 major, minor, patch; } SDL_version;
#define SDL_VERSION(v) \
    ((v)->major = SDL_MAJOR_VERSION, (v)->minor = SDL_MINOR_VERSION, \
     (v)->patch = SDL_PATCHLEVEL)
void SDL_GetVersion(SDL_version *v);

#define SDL_INIT_TIMER 0x01u
#define SDL_INIT_AUDIO 0x10u
#define SDL_INIT_VIDEO 0x20u
int SDL_InitSubSystem(Uint32 flags);
void SDL_Quit(void);
const char *SDL_GetError(void);

/* --- threads --- */
typedef struct SDL_Thread SDL_Thread;
typedef struct SDL_mutex  SDL_mutex;
typedef struct SDL_sem    SDL_sem;
typedef struct SDL_cond   SDL_cond;
#define SDL_MUTEX_TIMEDOUT 1

SDL_Thread *SDL_CreateThread(int (*fn)(void *), const char *name, void *data);
void SDL_WaitThread(SDL_Thread *thread, int *status);
SDL_mutex *SDL_CreateMutex(void);
void SDL_DestroyMutex(SDL_mutex *m);
int SDL_LockMutex(SDL_mutex *m);
int SDL_UnlockMutex(SDL_mutex *m);
SDL_sem *SDL_CreateSemaphore(Uint32 value);
void SDL_DestroySemaphore(SDL_sem *s);
int SDL_SemWait(SDL_sem *s);
int SDL_SemTryWait(SDL_sem *s);
int SDL_SemWaitTimeout(SDL_sem *s, Uint32 ms);
int SDL_SemPost(SDL_sem *s);
Uint32 SDL_SemValue(SDL_sem *s);
SDL_cond *SDL_CreateCond(void);
void SDL_DestroyCond(SDL_cond *c);
int SDL_CondWait(SDL_cond *c, SDL_mutex *m);
int SDL_CondSignal(SDL_cond *c);
int SDL_CondBroadcast(SDL_cond *c);

/* --- time --- */
typedef int SDL_TimerID;
typedef Uint32 (*SDL_TimerCallback)(Uint32 interval, void *param);
Uint32 SDL_GetTicks(void);
void SDL_Delay(Uint32 ms);
SDL_TimerID SDL_AddTimer(Uint32 interval, SDL_TimerCallback cb, void *param);
int SDL_RemoveTimer(SDL_TimerID id);

/* --- video --- */
typedef struct { int x, y, w, h; } SDL_Rect;
typedef struct { Uint8 r, g, b, a; } SDL_Color;
typedef struct { int ncolors; } SDL_Palette;
typedef struct { SDL_Palette *palette; Uint8 BitsPerPixel; } SDL_PixelFormat;
typedef struct
{
    SDL_PixelFormat *format;
    int w, h, pitch;
    void *pixels;
    Uint8 alpha;
    int owned;
} SDL_Surface;
typedef struct SDL_Window   SDL_Window;
typedef struct SDL_Renderer SDL_Renderer;
typedef struct SDL_Texture  SDL_Texture;
typedef struct SDL_Cursor   SDL_Cursor;

#define SDL_SWSURFACE               0
#define SDL_BLENDMODE_BLEND         1
#define SDL_TEXTUREACCESS_STREAMING 1
#define SDL_RENDERER_PRESENTVSYNC   4
#define SDL_WINDOW_FULLSCREEN       0x0001
#define SDL_WINDOW_RESIZABLE        0x0020
#define SDL_WINDOW_MAXIMIZED        0x0080
#define SDL_WINDOW_ALLOW_HIGHDPI    0x2000
#define SDL_WINDOWPOS_CENTERED      0x2FFF0000
#define SDL_HINT_RENDER_SCALE_QUALITY "SDL_RENDER_SCALE_QUALITY"
#define SDL_SYSTEM_CURSOR_ARROW     0
#define SDL_SYSTEM_CURSOR_HAND      11
#define SDL_MESSAGEBOX_INFORMATION  0x40

SDL_Surface *SDL_CreateRGBSurface(Uint32 flags, int w, int h, int depth,
                                  Uint32 r, Uint32 g, Uint32 b, Uint32 a);
SDL_Surface *SDL_CreateRGBSurfaceFrom(void *pixels, int w, int h, int depth,
                                      int pitch, Uint32 r, Uint32 g, Uint32 b,
                                      Uint32 a);
void SDL_FreeSurface(SDL_Surface *s);
SDL_Surface *SDL_ConvertSurface(SDL_Surface *s, const SDL_PixelFormat *f,
                                Uint32 flags);
SDL_Surface *SDL_LoadBMP(const char *file);
int SDL_FillRect(SDL_Surface *s, const SDL_Rect *r, Uint32 colour);
int SDL_BlitSurface(SDL_Surface *src, const SDL_Rect *srect,
                    SDL_Surface *dst, SDL_Rect *drect);
int SDL_SetSurfaceAlphaMod(SDL_Surface *s, Uint8 alpha);
int SDL_GetSurfaceAlphaMod(SDL_Surface *s, Uint8 *alpha);
int SDL_SetSurfaceBlendMode(SDL_Surface *s, int mode);
int SDL_SetPaletteColors(SDL_Palette *p, const SDL_Color *c, int first, int n);
Uint32 SDL_MasksToPixelFormatEnum(int bpp, Uint32 r, Uint32 g, Uint32 b,
                                  Uint32 a);
SDL_Window *SDL_CreateWindow(const char *t, int x, int y, int w, int h,
                             Uint32 flags);
Uint32 SDL_GetWindowFlags(SDL_Window *w);
void SDL_GetWindowSize(SDL_Window *win, int *w, int *h);
void SDL_SetWindowSize(SDL_Window *win, int w, int h);
void SDL_GetWindowPosition(SDL_Window *win, int *x, int *y);
void SDL_SetWindowPosition(SDL_Window *win, int x, int y);
SDL_Renderer *SDL_CreateRenderer(SDL_Window *w, int index, Uint32 flags);
void SDL_RenderGetLogicalSize(SDL_Renderer *r, int *w, int *h);
int SDL_RenderSetLogicalSize(SDL_Renderer *r, int w, int h);
int SDL_RenderClear(SDL_Renderer *r);
int SDL_RenderCopy(SDL_Renderer *r, SDL_Texture *t, const SDL_Rect *s,
                   const SDL_Rect *d);
void SDL_RenderPresent(SDL_Renderer *r);
SDL_Texture *SDL_CreateTexture(SDL_Renderer *r, Uint32 fmt, int access,
                               int w, int h);
void SDL_DestroyTexture(SDL_Texture *t);
int SDL_UpdateTexture(SDL_Texture *t, const SDL_Rect *r, const void *pixels,
                      int pitch);
int SDL_SetHint(const char *name, const char *value);
const char *SDL_GetHint(const char *name);
SDL_Cursor *SDL_CreateSystemCursor(int id);
void SDL_SetCursor(SDL_Cursor *c);
void SDL_FreeCursor(SDL_Cursor *c);
int SDL_ShowSimpleMessageBox(Uint32 flags, const char *title, const char *msg,
                             SDL_Window *w);

/* --- events --- */
typedef Sint32 SDL_Keycode;
enum
{
    SDL_QUIT            = 0x100,
    SDL_WINDOWEVENT     = 0x200,
    SDL_KEYDOWN         = 0x300,
    SDL_KEYUP,
    SDL_MOUSEMOTION     = 0x400,
    SDL_MOUSEBUTTONDOWN,
    SDL_MOUSEBUTTONUP,
    SDL_MOUSEWHEEL,
    SDL_USEREVENT       = 0x8000,
};
enum
{
    SDL_WINDOWEVENT_RESIZED      = 5,
    SDL_WINDOWEVENT_LEAVE        = 11,
    SDL_WINDOWEVENT_FOCUS_GAINED = 12,
    SDL_WINDOWEVENT_FOCUS_LOST   = 13,
};
#define SDL_RELEASED 0
#define SDL_PRESSED  1
#define SDL_BUTTON_LEFT   1
#define SDL_BUTTON_MIDDLE 2
#define SDL_BUTTON_RIGHT  3
#define SDL_BUTTON(x) (1 << ((x) - 1))

typedef struct { int scancode; SDL_Keycode sym; Uint16 mod; } SDL_Keysym;
typedef struct { Uint32 type, timestamp; Uint8 event; } SDL_WindowEvent;
typedef struct { Uint32 type, timestamp; Uint8 state;
                 SDL_Keysym keysym; } SDL_KeyboardEvent;
typedef struct { Uint32 type, timestamp; Uint32 state;
                 Sint32 x, y; } SDL_MouseMotionEvent;
typedef struct { Uint32 type, timestamp; Uint8 button, state, clicks;
                 Sint32 x, y; } SDL_MouseButtonEvent;
typedef struct { Uint32 type, timestamp; Sint32 x, y; } SDL_MouseWheelEvent;
typedef union
{
    Uint32 type;
    SDL_WindowEvent window;
    SDL_KeyboardEvent key;
    SDL_MouseMotionEvent motion;
    SDL_MouseButtonEvent button;
    SDL_MouseWheelEvent wheel;
} SDL_Event;

int SDL_WaitEvent(SDL_Event *ev);
int SDL_PushEvent(SDL_Event *ev);
void SDL_PumpEvents(void);
const char *SDL_GetKeyName(SDL_Keycode k);
int SDL_GetScancodeFromKey(SDL_Keycode k);

#define WEB_SCAN(x) ((x) | 0x40000000)
enum
{
    SDLK_UNKNOWN = 0, SDLK_BACKSPACE = 8, SDLK_TAB = 9, SDLK_RETURN = 13,
    SDLK_ESCAPE = 27, SDLK_SPACE = 32,
    SDLK_0 = '0', SDLK_1, SDLK_2, SDLK_3, SDLK_4, SDLK_5, SDLK_6, SDLK_7,
    SDLK_8, SDLK_9,
    SDLK_a = 'a', SDLK_b, SDLK_c, SDLK_d, SDLK_e, SDLK_f, SDLK_g, SDLK_h,
    SDLK_i, SDLK_j, SDLK_k, SDLK_l, SDLK_m, SDLK_n, SDLK_o, SDLK_p, SDLK_q,
    SDLK_r, SDLK_s, SDLK_t, SDLK_u, SDLK_v, SDLK_w, SDLK_x, SDLK_y, SDLK_z,
    SDLK_F1 = WEB_SCAN(58), SDLK_F2, SDLK_F3, SDLK_F4, SDLK_F5,
    SDLK_HOME = WEB_SCAN(74), SDLK_PAGEUP = WEB_SCAN(75),
    SDLK_END = WEB_SCAN(77), SDLK_PAGEDOWN = WEB_SCAN(78),
    SDLK_RIGHT = WEB_SCAN(79), SDLK_LEFT, SDLK_DOWN, SDLK_UP,
    SDLK_KP_ENTER = WEB_SCAN(88),
    SDLK_KP_1 = WEB_SCAN(89), SDLK_KP_2, SDLK_KP_3, SDLK_KP_4, SDLK_KP_5,
    SDLK_KP_6, SDLK_KP_7, SDLK_KP_8, SDLK_KP_9, SDLK_KP_0,
    SDLK_HELP = WEB_SCAN(117),
};

/* --- audio: always signed 16 bit stereo at the rate asked for --- */
#define AUDIO_U8     0x0008
#define AUDIO_S8     0x8008
#define AUDIO_U16LSB 0x0010
#define AUDIO_S16LSB 0x8010
#define AUDIO_U16MSB 0x1010
#define AUDIO_S16MSB 0x9010
#define AUDIO_S32LSB 0x8020
#define AUDIO_S32MSB 0x9020
#define AUDIO_F32LSB 0x8120
#define AUDIO_F32MSB 0x9120
#define AUDIO_S16SYS AUDIO_S16LSB
#define SDL_AUDIO_ALLOW_SAMPLES_CHANGE 8
typedef Uint32 SDL_AudioDeviceID;
typedef struct
{
    int freq;
    Uint16 format;
    Uint8 channels, silence;
    Uint16 samples;
    void (*callback)(void *userdata, Uint8 *stream, int len);
    void *userdata;
} SDL_AudioSpec;
typedef struct
{
    int needed, len, len_cvt, len_mult;
    double len_ratio;
    Uint8 *buf;
} SDL_AudioCVT;
SDL_AudioDeviceID SDL_OpenAudioDevice(const char *dev, int capture,
                                      const SDL_AudioSpec *want,
                                      SDL_AudioSpec *got, int changes);
void SDL_CloseAudioDevice(SDL_AudioDeviceID dev);
void SDL_PauseAudioDevice(SDL_AudioDeviceID dev, int pause);
int SDL_BuildAudioCVT(SDL_AudioCVT *cvt, Uint16 sf, Uint8 sc, int sr,
                      Uint16 df, Uint8 dc, int dr);
int SDL_ConvertAudio(SDL_AudioCVT *cvt);
int SDL_GetNumAudioDrivers(void);
const char *SDL_GetAudioDriver(int i);
const char *SDL_GetCurrentAudioDriver(void);
int SDL_GetNumAudioDevices(int capture);
const char *SDL_GetAudioDeviceName(int i, int capture);

/* --- loadable code: linked in, looked up by name (modules.c) --- */
void *SDL_LoadObject(const char *file);
void *SDL_LoadFunction(void *handle, const char *name);
void SDL_UnloadObject(void *handle);

#endif /* WEB_SDL_H */
