/* Linked round each codec and plugin (cc), first with START and then
 * without, so that modules.c can find the data in between. */
#ifdef START
#define MARK(name) __module_##name
#else
#define MARK(name) __module_##name##_end
#endif

char MARK(data)[16] __attribute__((aligned(16))) = { 1 };
char MARK(bss)[16]  __attribute__((aligned(16)));
