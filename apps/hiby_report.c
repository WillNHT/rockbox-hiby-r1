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

/* A report: the logs, packed as a GitHub issue. It is masked before it is
 * written, waits on the card in .rockbox/reports, and goes to whatever
 * .rockbox/report.conf names: docs/mods/reports.md. */

#include "config.h"
#include "system.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "version.h"
#include "hiby_bluetooth.h"
#include "hiby_wifi.h"
#include "hiby_report.h"
#include "debuglog-linux.h"

#define popen  hiby_popen
#define pclose hiby_pclose
#define system hiby_system

#define REPORT_CONF    PIVOT_ROOT ROCKBOX_DIR "/report.conf"
#define REPORT_DIR     PIVOT_ROOT ROCKBOX_DIR "/reports"
#define REPORT_SENDING REPORT_DIR "/sending.json"
#define REPORT_SLOTS   5
#define REPORT_WIFI    PIVOT_ROOT ROCKBOX_DIR "/wifi.conf"
#define REPORT_LOG     PIVOT_ROOT "/rockbox-bt-debug"
/* GitHub takes 65536 characters; the sections below add up to less */
#define REPORT_MAX     62000
#define REPORT_CHARS   65000

struct report
{
    char *text;
    size_t len;
};

/* ------------------------------------------------------------- masking */

static bool mac_at(const char *s)
{
    for (int i = 0; i < 6; i++, s += 3)
    {
        if (!isxdigit((unsigned char)s[0]) || !isxdigit((unsigned char)s[1]))
            return false;
        /* BlueZ has _ in paths and - for a device with no name */
        if (i < 5 && s[2] != ':' && s[2] != '_' && s[2] != '-')
            return false;
    }
    return true;
}

static void blot(char *from, char *to, char with)
{
    while (from < to)
        *from++ = with;
}

/* From the end of mark, when line has it, up to a character in stop */
static void blot_after(char *line, const char *mark, const char *stop)
{
    for (char *p = line; (p = strstr(p, mark)); )
    {
        /* bssid=: an address, masked as one */
        bool other = !strncmp(mark, "ssid", 4) && p > line && p[-1] == 'b';
        p += strlen(mark);
        if (!other)
            blot(p, p + strcspn(p, stop), '*');
    }
}

/* One line: what wpa_cli, ifconfig and the Wi-Fi driver print, and what
 * older logs hold */
static void mask_line(char *line)
{
    char *p, *end = line + strlen(line);

    for (p = line; end - p >= 17; p++)
    {
        char *tab = p + 17;

        if ((p > line && isxdigit((unsigned char)p[-1])) || !mac_at(p))
            continue;
        /* the last two tell one device from another */
        for (int i = 0; i < 4; i++)
            p[i*3] = p[i*3 + 1] = 'x';
        /* scan_results: address, frequency, signal, flags, name */
        for (int i = 0; i < 4 && tab; i++)
            tab = strchr(i ? tab + 1 : tab, '\t');
        if (tab)
            blot(tab + 1, end, '*');
    }
    /* list_networks: number, name, address or "any", flags */
    for (p = line; (p = strchr(p, '\t')); p++)
    {
        char *next = strchr(p + 1, '\t');
        if (next && p > line && isdigit((unsigned char)p[-1]) &&
            (!strncmp(next + 1, "any\t", 4) || !strncmp(next + 1, "xx:", 3)))
            blot(p + 1, next, '*');
    }
    /* the state line of builds before v0.43 ended in the network's name */
    if ((p = strstr(line, ": state ")) && (p = strstr(p, "-> ")) && end - p > 5)
        blot(p + 5, end, '*');
    blot_after(line, "ssid=", "");
    blot_after(line, "ssid \"", "\"");
    blot_after(line, " psk", "");
    blot_after(line, "psk=", "");
    blot_after(line, "inet6 addr: ", " ");
    blot_after(line, "github_pat_", " \"");
    blot_after(line, "ghp_", " \"");
}

/* A saved network's name or password, wherever it turns up. A name becomes
 * the number of the network, to tell them apart. */
static void mask_word(char *text, const char *word, char with)
{
    size_t len = strlen(word);

    if (len >= 3)
        for (char *p = text; (p = strstr(p, word)); p += len)
            blot(p, p + len, with);
}

static void mask_saved(char *text)
{
    char line[256];
    int net = 0;
    FILE *fp = fopen(REPORT_WIFI, "r");

    while (fp && fgets(line, sizeof(line), fp))
    {
        char *word = strchr(line, '"'), *end = strrchr(line, '"');
        if (!word || end == word)
            continue;
        *end = '\0';
        if (strstr(line, "ssid="))
            mask_word(text, word + 1, '0' + net++ % 10);
        else if (strstr(line, "psk="))
            mask_word(text, word + 1, '*');
    }
    if (fp)
        fclose(fp);
}

/* What was just added from outside: r->text from start on */
static void mask(struct report *r, size_t start)
{
    char *p, *end;

    for (size_t i = start; i < r->len; i++)
        /* a NUL would end it here, a ` its block in the issue */
        if (r->text[i] == '\0' || r->text[i] == '`')
            r->text[i] = '\'';
    for (p = r->text + start; p < r->text + r->len; p = end + 1)
    {
        end = p + strcspn(p, "\n");
        char was = *end;
        *end = '\0';
        mask_line(p);
        *end = was;
    }
    mask_saved(r->text + start);
}

/* ------------------------------------------------------------ gathering */

static void add(struct report *r, const char *format, ...)
{
    va_list ap;
    int n;

    va_start(ap, format);
    n = vsnprintf(r->text + r->len, REPORT_MAX - r->len, format, ap);
    va_end(ap);
    if (n > 0)
        r->len = MIN(r->len + n, (size_t)REPORT_MAX - 1);
}

static void add_from(struct report *r, FILE *fp, size_t most)
{
    size_t start = r->len;

    most = MIN(most, REPORT_MAX - 1 - r->len);
    r->len += fread(r->text + r->len, 1, most, fp);
    r->text[r->len] = '\0';
    mask(r, start);
}

/* The last most bytes of a file, from a whole line on */
static void add_tail(struct report *r, const char *path, size_t most)
{
    FILE *fp = fopen(path, "r");
    long size;
    int c;

    if (!fp)
        return;
    fseek(fp, 0, SEEK_END);
    size = ftell(fp);
    if (size > (long)most)
    {
        fseek(fp, size - most, SEEK_SET);
        while ((c = fgetc(fp)) != EOF && c != '\n');
    }
    else
        rewind(fp);
    add_from(r, fp, most);
    fclose(fp);
}

static void add_output(struct report *r, const char *cmd, size_t most)
{
    FILE *fp = popen(cmd, "r");

    if (!fp)
        return;
    add_from(r, fp, most);
    pclose(fp);
}

static void add_title(struct report *r, const char *title)
{
    add(r, "\n### %s\n```text\n", title);
}

static void add_end(struct report *r)
{
    add(r, "%s```\n", r->text[r->len - 1] == '\n' ? "" : "\n");
}

static void gather(struct report *r, const char *note)
{
    size_t start = r->len, had;
    struct stat st;

    add(r, "%s\n", note);
    mask(r, start);
    add(r, "\n- **Version:** %s (%s)\n- **Last session:** %s\n",
        rbversion, MODEL_NAME, debuglog_last_session());

    add_title(r, "System");
    add_output(r, "date; uptime; grep -E '^(Mem|Cached|Shmem)' /proc/meminfo; "
                  "df -k " PIVOT_ROOT " | tail -n 1; cat /proc/version", 1500);
    add_end(r);

    add_title(r, "crash.log");
    add_tail(r, PIVOT_ROOT ROCKBOX_DIR "/crash.log", 11000);
    add_end(r);

    add_title(r, "Last actions");
    start = r->len;
    if (r->len + 8192 < REPORT_MAX)
        r->len += debuglog_trail(r->text + r->len, 8192);
    r->text[r->len] = '\0';
    mask(r, start);
    add_end(r);

    add_title(r, "Log");
    had = stat(REPORT_LOG ".log", &st) == 0 ? MIN(st.st_size, 20000) : 0;
    add_tail(r, REPORT_LOG ".old.log", 20000 - had);
    add_tail(r, REPORT_LOG ".log", 20000);
    add_end(r);

    add_title(r, "Wi-Fi");
    add_tail(r, PIVOT_ROOT "/rockbox-wifi-debug.log", 3000);
    add_end(r);

    add_title(r, "Kernel");
    add_output(r, "dmesg | tail -c 6000", 6000);
    add_end(r);

    /* what it said before a reset, where the kernel keeps that */
    add_title(r, "Kernel before the last boot");
    add_output(r, "cat /sys/fs/pstore/* /proc/last_kmsg 2>/dev/null | tail -c 3000", 3000);
    add_end(r);

    add_title(r, "Processes");
    add_output(r, "ps", 2500);
    add_end(r);

    add_title(r, "config.cfg");
    add_tail(r, PIVOT_ROOT ROCKBOX_DIR "/config.cfg", 4000);
    add_end(r);
}

/* -------------------------------------------------------------- packing */

/* How long the UTF-8 character at s is, 0 if it is not one: GitHub turns
 * down the whole report for a tag in another encoding */
static int utf8_len(const unsigned char *s)
{
    int n = s[0] < 0xc2 ? 0 : s[0] < 0xe0 ? 2 : s[0] < 0xf0 ? 3 : s[0] < 0xf5 ? 4 : 0;

    for (int i = 1; i < n; i++)
        if ((s[i] & 0xc0) != 0x80)
            return 0;
    /* too long for what it is, a surrogate, or past the last there is */
    if ((s[0] == 0xe0 && s[1] < 0xa0) || (s[0] == 0xed && s[1] > 0x9f) ||
        (s[0] == 0xf0 && s[1] < 0x90) || (s[0] == 0xf4 && s[1] > 0x8f))
        return 0;
    return n;
}

static void put_json(FILE *fp, const char *text, size_t most)
{
    const unsigned char *s = (const unsigned char *)text;
    size_t chars = 0;

    for (; *s && chars < most; chars++)
    {
        int n = utf8_len(s);

        if (n)
        {
            fwrite(s, 1, n, fp);
            s += n;
            continue;
        }
        if (*s == '"' || *s == '\\')
            fprintf(fp, "\\%c", *s);
        else if (*s == '\n')
            fputs("\\n", fp);
        else if (*s == '\t')
            fputs("\\t", fp);
        else if (*s == '@')
        {
            /* a track or a network called @somebody would ping them */
            fputs("(at)", fp);
            chars += 3;
        }
        else
            fputc(*s < ' ' || *s >= 0x7f ? '?' : *s, fp);
        s++;
    }
}

static void slot_path(char *path, size_t len, int slot)
{
    snprintf(path, len, REPORT_DIR "/%d.json", slot);
}

bool hiby_report_save(const char *note)
{
    char path[80], from[80], title[200];
    struct report r = { malloc(REPORT_MAX), 0 };
    int slot;
    bool ok;
    FILE *fp;

    if (!r.text)
        return false;
    r.text[0] = '\0';
    hiby_debug_log("report: %s", note);
    gather(&r, note);

    /* its first line, as masked */
    snprintf(title, sizeof(title), "%s: %.*s", rbversion,
             (int)strcspn(r.text, "\n"), r.text[0] == '\n' ? "" : r.text);

    mkdir(REPORT_DIR, 0777);
    fp = fopen(REPORT_DIR "/new.tmp", "w");
    if (!fp)
    {
        free(r.text);
        return false;
    }
    fputs("{\"title\":\"", fp);
    put_json(fp, title, 200);
    fputs("\",\"body\":\"", fp);
    put_json(fp, r.text, REPORT_CHARS);
    fputs("\"}\n", fp);
    ok = !ferror(fp);
    ok = fclose(fp) == 0 && ok;
    free(r.text);

    /* the oldest goes when all are taken */
    for (slot = 1; slot <= REPORT_SLOTS; slot++)
    {
        slot_path(path, sizeof(path), slot);
        if (access(path, F_OK) != 0)
            break;
    }
    if (slot > REPORT_SLOTS)
    {
        for (slot = 1; slot < REPORT_SLOTS; slot++)
        {
            slot_path(path, sizeof(path), slot);
            slot_path(from, sizeof(from), slot + 1);
            rename(from, path);
        }
        slot_path(path, sizeof(path), slot);
    }
    /* whole or not at all */
    if (ok && rename(REPORT_DIR "/new.tmp", path) == 0)
        return true;
    unlink(REPORT_DIR "/new.tmp");
    return false;
}

/* -------------------------------------------------------------- sending */

bool hiby_report_has_address(void)
{
    return access(REPORT_CONF, F_OK) == 0;
}

/* REPORT_SENDING to the url in report.conf, with the token it has there. It
 * is curl's own config file, so the token is on no command line. A token
 * only goes out encrypted. */
static bool send_one(void)
{
    char line[256] = "";
    FILE *fp = popen("s=; grep -qi authorization " REPORT_CONF " && s='--proto =https'; "
                     HIBY_CURL "$s -m 60 -K " REPORT_CONF
                     " -H 'Content-Type: application/json' --data-binary @" REPORT_SENDING
                     " -o /tmp/rbreport.out -w '%{http_code}\\n' 2>&1", "r");
    int code = 0;

    while (fp && fgets(line, sizeof(line), fp))
    {
        code = atoi(line);
        if (code < 200 || code > 299)
            hiby_debug_log("report: %s", line);
    }
    if (fp)
        pclose(fp);
    if (code >= 200 && code <= 299)
        return true;
    /* what the other end had against it */
    fp = code ? fopen("/tmp/rbreport.out", "r") : NULL;
    if (fp && fgets(line, sizeof(line), fp))
        hiby_debug_log("report: %s", line);
    if (fp)
        fclose(fp);
    return false;
}

bool hiby_report_send(void)
{
    char path[80];

    if (!hiby_report_has_address())
        return false;
    system(HIBY_CURL_SETUP);
    /* the one a power cut or a lost network left goes first */
    for (int slot = 0; slot <= REPORT_SLOTS; slot++)
    {
        slot_path(path, sizeof(path), slot);
        if (slot && access(REPORT_SENDING, F_OK) != 0)
            rename(path, REPORT_SENDING);
        if (access(REPORT_SENDING, F_OK) != 0)
            continue;
        if (!send_one())
            return false;
        unlink(REPORT_SENDING);
        hiby_debug_log("report: sent");
    }
    return true;
}
