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

/* What the player was doing, for a bug that cannot be made to happen again.
 *
 * Lines go to rockbox-bt-debug.log in the root of the card. They also go to
 * the trail, with every action and splash: the last 8 KB, in a file in /tmp
 * that is mapped, not written. Rockbox killed for memory has no time to save
 * anything, but /tmp outlives it, and the next Rockbox finds the trail there.
 *
 * Any thread may log, down to the audio thread with its 5 KB of stack: hence
 * vuprintf(), and one static line under the lock. Otherwise only libc here,
 * as in crashlog-linux.c. */

#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "vuprintf.h"
#include "version.h"
#include "debuglog-linux.h"

#define LOG_MAX       (512*1024)
#define TRAIL_SIZE    8192      /* a power of two: pos wraps */
#define TRAIL_MAGIC   0x4c494152
#ifndef TRAIL_FILE
#define TRAIL_FILE    "/tmp/rockbox-trail"
#endif
#ifndef BOOT_ID
#define BOOT_ID       "/proc/sys/kernel/random/boot_id"
#endif

struct trail
{
    unsigned int magic;
    unsigned int pos;           /* bytes ever written */
    char text[TRAIL_SIZE];
};

static struct trail trail_ram;  /* when /tmp has no room for it */
static struct trail *trail = &trail_ram;
static char log_path[256], log_old[256], session_path[256];
static const char *last_session = "unknown";
static pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;
static bool held;
static volatile bool crashed;

static char line[400];          /* under log_lock */
static size_t line_len;

static int line_push(void *userp, int c)
{
    (void)userp;
    /* one line each, whatever a command printed */
    if ((unsigned char)c < ' ' && c != '\t')
        c = ' ';
    /* the newline still has to fit */
    if (line_len >= sizeof(line) - 1)
        return 0;
    line[line_len++] = c;
    return 1;
}

static void line_add(const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    vuprintf(line_push, NULL, format, ap);
    va_end(ap);
}

/* With log_lock held; false if there is nothing in it, as in half of what
 * bluetoothctl prints */
static bool line_text(const char *format, va_list ap)
{
    size_t start = line_len;

    vuprintf(line_push, NULL, format, ap);
    while (line_len > start && line[line_len - 1] == ' ')
        line_len--;
    return line_len > start;
}

/* With log_lock held. Seconds since the kernel started: the clock may be
 * wrong, or set in between. */
static void line_start(bool date)
{
    struct timespec up;

    line_len = 0;
    if (date)
    {
        struct tm tm;
        time_t now = time(NULL);
        localtime_r(&now, &tm);
        line_add("%02d-%02d %02d:%02d:%02d ", tm.tm_mon + 1, tm.tm_mday,
                 tm.tm_hour, tm.tm_min, tm.tm_sec);
    }
    clock_gettime(CLOCK_MONOTONIC, &up);
    line_add("%ld.%d ", (long)up.tv_sec, (int)(up.tv_nsec / 100000000));
}

static void line_to_trail(void)
{
    line[line_len++] = '\n';
    for (size_t i = 0; i < line_len; i++)
        trail->text[(trail->pos + i) % TRAIL_SIZE] = line[i];
    trail->pos += line_len;
}

static void line_to_card(void)
{
    ssize_t n;
    int fd;

    if (held || !log_path[0])
        return;
    fd = open(log_path, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0 && lseek(fd, 0, SEEK_END) > LOG_MAX)
    {
        close(fd);
        rename(log_path, log_old);
        fd = open(log_path, O_WRONLY | O_CREAT | O_APPEND, 0666);
    }
    if (fd < 0)
        return;
    n = write(fd, line, line_len);
    (void)n;
    close(fd);
}

void hiby_debug_log(const char *format, ...)
{
    va_list ap;

    pthread_mutex_lock(&log_lock);
    line_start(true);
    va_start(ap, format);
    if (line_text(format, ap))
    {
        line_to_trail();
        line_to_card();
    }
    va_end(ap);
    pthread_mutex_unlock(&log_lock);
}

void debuglog_crumb(const char *format, ...)
{
    va_list ap;

    pthread_mutex_lock(&log_lock);
    line_start(false);
    va_start(ap, format);
    if (line_text(format, ap))
        line_to_trail();
    va_end(ap);
    pthread_mutex_unlock(&log_lock);
}

/* The numbers in action.h. A held key or a drag repeats one many times over:
 * the first is a line, and how many followed goes in front of the next. */
void debuglog_action(int context, int action)
{
    static int last_context, last_action, repeats;

    if (context == last_context && action == last_action)
    {
        repeats++;
        return;
    }
    if (repeats)
        debuglog_crumb("action %d/%d, %d more", last_context, last_action,
                       repeats);
    last_context = context;
    last_action = action;
    repeats = 0;
    debuglog_crumb("action %d/%d", context, action);
}

/* The two pieces of the ring, oldest first */
static size_t trail_piece(int piece, const char **text)
{
    unsigned int at = trail->pos % TRAIL_SIZE;

    if (piece == 0)
    {
        *text = trail->text + at;
        return trail->pos > TRAIL_SIZE ? TRAIL_SIZE - at : 0;
    }
    *text = trail->text;
    return at;
}

size_t debuglog_trail(char *buf, size_t len)
{
    size_t total = 0;

    pthread_mutex_lock(&log_lock);
    for (int i = 0; i < 2; i++)
    {
        const char *text;
        size_t n = trail_piece(i, &text);
        if (n > len - total)
            n = len - total;
        memcpy(buf + total, text, n);
        total += n;
    }
    pthread_mutex_unlock(&log_lock);
    return total;
}

static void write_trail(int fd)
{
    for (int i = 0; i < 2; i++)
    {
        const char *text;
        size_t len = trail_piece(i, &text);
        ssize_t n = write(fd, text, len);
        (void)n;
    }
}

void debuglog_crashed(int fd)
{
    ssize_t n;

    /* no lock: whoever crashed may hold it */
    crashed = true;
    n = write(fd, "before it:\n", 11);
    write_trail(fd);
    fd = open(session_path, O_WRONLY | O_APPEND);
    if (fd >= 0)
    {
        n = write(fd, "crash\n", 6);
        close(fd);
    }
    (void)n;
}

void debuglog_hold(bool hold)
{
    pthread_mutex_lock(&log_lock);
    held = hold;
    pthread_mutex_unlock(&log_lock);
}

bool debuglog_held(void)
{
    return held;
}

void debuglog_end(const char *how)
{
    if (crashed)
        return;
    hiby_debug_log("end: %s", how);
    if (!held)
        unlink(session_path);
}

/* The file is there from start to end: found at the start, the last session
 * had no end. The kernel's boot ID in it tells Rockbox going away under a
 * running kernel from the whole player going. */
static const char *read_session(const char *boot_id)
{
    char was[128];
    int fd = open(session_path, O_RDONLY);
    ssize_t n;

    if (fd < 0)
        return "clean";
    n = read(fd, was, sizeof(was) - 1);
    close(fd);
    was[n > 0 ? n : 0] = '\0';
    if (strstr(was, "crash\n"))
        return "crashed, see crash.log";
    if (boot_id[0] && !strncmp(was, boot_id, strlen(boot_id)))
        return "killed: Rockbox went, the player kept running";
    return "the player was reset or lost power";
}

void debuglog_init(const char *root)
{
    char boot_id[40] = "";
    int fd;
    ssize_t n;
    bool killed;

    snprintf(log_path, sizeof(log_path), "%s/rockbox-bt-debug.log", root);
    snprintf(log_old, sizeof(log_old), "%s/rockbox-bt-debug.old.log", root);
    snprintf(session_path, sizeof(session_path), "%s/.rockbox/session", root);
    tzset();

    fd = open(TRAIL_FILE, O_RDWR | O_CREAT, 0600);
    if (fd >= 0)
    {
        void *map = MAP_FAILED;
        if (ftruncate(fd, sizeof(struct trail)) == 0)
            map = mmap(NULL, sizeof(struct trail), PROT_READ | PROT_WRITE,
                       MAP_SHARED, fd, 0);
        close(fd);
        if (map != MAP_FAILED)
            trail = map;
    }

    fd = open(BOOT_ID, O_RDONLY);
    if (fd >= 0)
    {
        n = read(fd, boot_id, 36);
        boot_id[n > 0 ? n : 0] = '\0';
        close(fd);
    }
    last_session = read_session(boot_id);
    killed = !strncmp(last_session, "killed", 6);

    /* a crash has its trail in crash.log already */
    if (killed && trail->magic == TRAIL_MAGIC &&
        (fd = open(log_path, O_WRONLY | O_CREAT | O_APPEND, 0666)) >= 0)
    {
        n = write(fd, "--- the end of the last session:\n", 33);
        write_trail(fd);
        n = write(fd, "---\n", 4);
        close(fd);
    }
    trail->pos = 0;
    trail->magic = TRAIL_MAGIC;

    fd = open(session_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0)
    {
        n = write(fd, boot_id, strlen(boot_id));
        n = write(fd, "\n", 1);
        close(fd);
    }
    (void)n;
    hiby_debug_log("start: %s, last session: %s", rbversion, last_session);
}

const char *debuglog_last_session(void)
{
    return last_session;
}
