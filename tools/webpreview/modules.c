/* Codecs and plugins, which the simulator loads as shared objects through
 * SDL. Here they are linked in, and the .codec, .rock and .ovl files on the
 * card hold just a name. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL.h>

struct module
{
    const char *name;
    const void *header;
    char *data, *data_end, *bss, *bss_end;
    char *fresh;                /* .data as it was before the first load */
    int open;
};

#define MODULE(name, id) \
    extern const char rbmod_##id[]; \
    extern char rbmod_##id##_data[], rbmod_##id##_data_end[]; \
    extern char rbmod_##id##_bss[], rbmod_##id##_bss_end[];
#include "modules.h"            /* written by build.sh */
#undef MODULE

static struct module modules[] =
{
#define MODULE(name, id) \
    { name, rbmod_##id, rbmod_##id##_data, rbmod_##id##_data_end, \
      rbmod_##id##_bss, rbmod_##id##_bss_end, NULL, 0 },
#include "modules.h"
};

void *SDL_LoadObject(const char *file)
{
    char name[64] = "";
    unsigned i;
    FILE *f = fopen(file, "r");
    if (!f)
        return NULL;
    if (fgets(name, sizeof(name), f))
        name[strcspn(name, "\n")] = 0;
    fclose(f);

    for (i = 0; i < sizeof(modules) / sizeof(modules[0]); i++)
    {
        struct module *m = &modules[i];
        size_t size = m->data_end - m->data;
        if (strcmp(m->name, name))
            continue;
        /* A program starts with its variables as they were compiled, and
         * one that is still loaded (a plugin that stays resident) keeps
         * them, as dlopen() would have it. */
        if (m->open++ == 0)
        {
            if (!m->fresh)
                m->fresh = memcpy(malloc(size), m->data, size);
            else
            {
                memcpy(m->data, m->fresh, size);
                memset(m->bss, 0, m->bss_end - m->bss);
            }
        }
        return m;
    }
    return NULL;
}

void *SDL_LoadFunction(void *handle, const char *name)
{
    struct module *m = handle;
    return strcmp(name, "__header") ? NULL : (void *)m->header;
}

void SDL_UnloadObject(void *handle)
{
    ((struct module *)handle)->open--;
}
