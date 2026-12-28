/* thread-sdl.c ends a thread by jumping back into its start routine, which
 * lets go of the big lock and returns. A fiber lets go of it here and is
 * not switched to again. */
#include <setjmp.h>
void web_thread_exit(void) __attribute__((noreturn));
#undef setjmp
#undef longjmp
#define setjmp(env)     (0 * sizeof(env))
#define longjmp(env, v) (SDL_UnlockMutex(m), web_thread_exit())
