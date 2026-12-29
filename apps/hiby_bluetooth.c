/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/_ \ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2026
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

#include "config.h"
#include "lang.h"
#include "settings.h"
#include "hiby_bluetooth.h"
#include "hiby_wifi.h"

#ifdef HAVE_HIBY_BLUETOOTH

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include "kernel.h"
#include "audio.h"
#include "action.h"
#include "button.h"
#include "menu.h"
#include "misc.h"
#include "splash.h"
#include "gui/list.h"
#include "yesno.h"
#include "sound.h"
#include "talk.h"
#include "pcm.h"
#include "pcm_mixer.h"
#include "fixedpoint.h"
#ifndef SIMULATOR
#include "button-devinput.h"
#endif

/* Pipes and processes here are the OS's, not Rockbox's files */
#undef open
#undef read
#undef write
#undef close

#define S(id) ((const char *)str(id))

/* Bluetooth is BlueZ (bluetoothctl) and bluealsa (bluealsa-cli), both only
 * reachable through their command line tools, and every one of them can
 * take seconds. Rockbox's threads all share one OS thread here, so they run
 * on a pthread of their own - the worker - and the UI never waits on them:
 * it posts a job and redraws from the state the worker publishes.
 *
 * The worker never calls into Rockbox. What has to happen on Rockbox's side
 * (switching the PCM, the headset's keys) is picked up by the
 * button tick through bt_pending_event() and done in bt_sync() on whatever
 * thread is reading events, the way a headphone plug is. */

#define BT_MAX_DEVICES   24
#define BT_NAME_LEN      64
#define BT_TITLE_LEN     192    /* a video's can be a hundred characters */
#define BT_MAX_CODECS    8
#define BT_CODEC_LEN     16
#define BT_LOCAL_PLAYBACK_DEVICE "plughw:0,0"
#define BT_REMOTE_INPUT_IDX 4   /* the one poll slot for a dynamic node */
#define BT_FIRST_DYNAMIC_NODE 4 /* /dev/input/event4 on: added at run time */
#define BT_HCI           "/sys/class/bluetooth/hci0"
#define BT_DIR           PIVOT_ROOT ROCKBOX_DIR
#define BT_BOOT_FILE     BT_DIR "/rb_bt_on.txt"   /* the bootloader reads it too */
#define BT_LAST_FILE     BT_DIR "/rb_bt_last.txt"
#define BT_OFFSET_FILE   BT_DIR "/rb_bt_offsets.txt"  /* "<mac> <ms>" a line */
#define BT_RX_FILE       BT_DIR "/rb_bt_rx.txt"   /* there while Receive Audio is on */

/* hiby/pcm-alsa-hiby.c and pcm-alsa.c */
int pcm_alsa_switch_playback_device(const char *device);
void hiby_pcm_set_bt_mac(const char *mac);
void hiby_pcm_set_low_latency(bool on);
const char *hiby_pcm_get_bt_mac(void);
bool hiby_pcm_mirror_active(void);
bool hiby_pcm_bt_lost(void);
/* hiby/hibylinux_codec.c */
void hiby_bt_mixer_full(void);
/* hiby/bt-rx-hiby.c */
void hiby_bt_rx_start(const char *mac);
void hiby_bt_rx_stop(void);
bool hiby_bt_rx_loud(long within);
bool hiby_bt_rx_stalled(void);
void hiby_bt_rx_volume(int percent);

struct bt_device
{
    char mac[18];
    char name[BT_NAME_LEN];
    bool paired;
    signed char battery;    /* percent, -1 if the headset does not say */
};

/* What the sender is playing, as its AVRCP player says */
struct bt_now
{
    char title[BT_TITLE_LEN], artist[BT_NAME_LEN], album[BT_NAME_LEN];
    int status;             /* 0 stopped, 1 playing, 2 paused */
    unsigned long pos, dur; /* ms, pos as it was at tick 'at' */
    long at;
    int vol;                /* AVRCP 0..127, -1 if it does not say */
};

enum { BT_OFF, BT_STARTING, BT_ON };
enum { RX_SETTLED, RX_TURNING_ON, RX_TURNING_OFF };
/* Searching takes the radio from whatever plays over it, and that is then
 * all gaps: with a headset or a sender connected it waits to be asked */
enum { SEARCH_NO, SEARCH_IF_FREE, SEARCH_ASKED };

enum bt_job
{
    BT_JOB_NONE, BT_JOB_ON, BT_JOB_OFF, BT_JOB_CONNECT, BT_JOB_DISCONNECT,
    BT_JOB_FORGET, BT_JOB_FORGET_ALL, BT_JOB_CODEC, BT_JOB_RECEIVE,
};

/* Everything the worker shares with the UI, under bt_mtx. The worker only
 * holds it to copy, never across a command. */
static struct
{
    struct bt_device dev[BT_MAX_DEVICES];
    int count;
    char link[18];          /* the headset whose A2DP sink is up */
    char rx[18];            /* the PC or phone playing to us */
    char codec[BT_CODEC_LEN];
    char codecs[BT_MAX_CODECS][BT_CODEC_LEN];
    int ncodecs;
    int rate;
    char busy[18];          /* being paired or connected */
    bool pairing;           /* busy is being paired */
    char last[18];          /* the last headset that played */
    int msg;                /* lang id the screen shows once, 0 if none */
    char passkey[8];        /* waiting for the user to confirm it */
    int answer;             /* to the passkey: 1 yes, 0 no, -1 not yet */
    bool screen;            /* the Bluetooth screen is open: be visible */
    int search;             /* and its devices page: SEARCH_* */
    bool scanning;
    long scan_since;        /* tick discovery (re)started */
    enum bt_job job;        /* UI -> worker, one slot: the latest wins */
    char job_mac[18];
    char job_arg[BT_CODEC_LEN];
    struct bt_now now;      /* the sender's track */
    char rx_name[BT_NAME_LEN]; /* and the sender's name */
    char rx_cmd[12];        /* UI -> worker: a MediaPlayer1 method */
} bt = { .now.vol = -1 };

static pthread_mutex_t bt_mtx = PTHREAD_MUTEX_INITIALIZER;
static int bt_wake[2] = { -1, -1 };

/* Read without the lock, from the tick too */
static volatile int bt_power = BT_OFF;
static volatile int bt_gen;         /* bumped on any change: screens redraw */
static volatile int bt_link_gen;    /* the link changed, or wants routing again */
static volatile bool bt_linked;
static volatile bool bt_relink;     /* its PCM went: drop the link, find it again */
static volatile int bt_input_node = -1;
static volatile bool bt_rx_on;      /* Receive Audio: bluealsa takes a2dp-sink too */
static volatile bool bt_rx_linked;
static volatile int bt_rx_gen;      /* the sender changed */
static volatile int bt_rx_switching; /* Receive Audio on its way: RX_TURNING_* */
static volatile int bt_duck_now;    /* % the music is ducked under the sender */

static void bt_mix_apply(void);

/* --------------------------------------------------------------- logging */

#ifndef HAVE_DEBUGLOG
void hiby_debug_log(const char *format, ...)
{
    (void)format;
}
#endif

/* ------------------------------------------------- the commands, or a fake */

#ifdef SIMULATOR
/* No BlueZ on a desktop: a few made up devices, so the screens can be
 * looked at. One headset is connected from the start. */
static struct { const char *mac, *name; bool paired; } sim_dev[] = {
    { "00:1B:66:A1:B2:C3", "Sony WH-1000XM4",  true  },
    { "7C:2E:BD:10:20:30", "Galaxy Buds2 Pro", true  },
    { "F8:DF:15:40:50:60", "JBL Flip 5",       false },
    { "34:88:5D:70:80:90", "Car Audio",        false },
    { "AC:DE:48:00:11:22", "Desktop PC",       true  },
};
static char sim_link[18] = "00:1B:66:A1:B2:C3";
static char sim_out[1024];
/* RB_SIM_BT_RX=1 in the environment: a PC plays to us as well; =paused,
 * it starts paused, so the keys are the player's until it plays */
#define SIM_RX "AC_DE_48_00_11_22"
static bool sim_rx_paused, sim_started;
static const int sim_rx_vol = 96;
/* POSIX 2008; the simulator's feature macros leave it undeclared */
FILE *fmemopen(void *buf, size_t size, const char *mode);

static FILE *bt_popen(const char *cmd)
{
    const char *c = strchr(cmd, ':');
    char mac[18] = "";
    size_t n = 0;
    unsigned i;

    if (c && c - cmd >= 2)
        snprintf(mac, sizeof(mac), "%.17s", c - 2);
    sim_out[0] = '\0';
    if (!sim_started)
    {
        sim_started = true;
        sim_rx_paused = getenv("RB_SIM_BT_RX")
                        && !strcmp(getenv("RB_SIM_BT_RX"), "paused");
    }
    if (strstr(cmd, "GetManagedObjects"))
        strcpy(sim_out, "dev_" SIM_RX "/fd0\ndev_" SIM_RX "/player0\n");
    else if (strstr(cmd, "MediaPlayer1.P"))
        sim_rx_paused = strstr(cmd, "Pause") != NULL;
    else if (strstr(cmd, "GetAll"))
        snprintf(sim_out, sizeof(sim_out),
                 "method return\n string \"Status\"\n variant string \"%s\"\n"
                 " string \"Position\"\n variant uint32 83000\n"
                 " string \"Track\"\n variant array [\n"
                 " string \"Title\"\n variant string \"Weightless, Parts 1-6 (Official Extended Version)\"\n"
                 " string \"Artist\"\n variant string \"Marconi Union\"\n"
                 " string \"Album\"\n variant string \"Ambient Transmissions\"\n"
                 " string \"Duration\"\n variant uint32 480000\n ]\n"
                 "method return\n variant uint16 %d\n",
                 sim_rx_paused ? "paused" : "playing", sim_rx_vol);
    else if (strstr(cmd, "paired-devices") || strstr(cmd, "devices"))
    {
        bool paired_only = strstr(cmd, "aired") != NULL;
        /* what goes on in the air meanwhile comes out as well, as
           bluetoothctl 5.54 colours it */
        n = snprintf(sim_out, sizeof(sim_out),
                     "[\001\033[0;93m\002CHG\001\033[0m\002] Device 5C:F3:70:9A:BC:DE"
                     " UUIDs: 0000fe9f-0000-1000-8000-00805f9b34fb\n"
                     "[\001\033[0;92m\002NEW\001\033[0m\002] Device 6E:11:22:33:44:55"
                     " 6E-11-22-33-44-55\n");
        for (i = 0; i < sizeof(sim_dev)/sizeof(sim_dev[0]); i++)
            if (sim_dev[i].paired || !paired_only)
                n += snprintf(sim_out + n, sizeof(sim_out) - n, "Device %s %s\n",
                              sim_dev[i].mac, sim_dev[i].name);
    }
    else if (strstr(cmd, "list-pcms"))
    {
        char u[18];
        for (i = 0; i < 17; i++)
            u[i] = sim_link[i] == ':' ? '_' : sim_link[i];
        u[17] = '\0';
        snprintf(sim_out, sizeof(sim_out), sim_link[0] ?
                 "/org/bluealsa/hci0/dev_%s/a2dpsrc/sink\n" : "", u);
        if (getenv("RB_SIM_BT_RX"))
            strcat(sim_out, "/org/bluealsa/hci0/dev_" SIM_RX "/a2dpsnk/source\n");
        strcat(sim_out, "rc=0\n");
    }
    else if (strstr(cmd, "bluealsa-cli info"))
        strcpy(sim_out, "Sampling: 96000 Hz\nAvailable codecs: SBC AAC LDAC\n"
                        "Selected codec: LDAC\n");
    else if (strstr(cmd, "bluetoothctl info") && !strcmp(mac, sim_link))
        strcpy(sim_out, "\tBattery Percentage: 0x50 (80)\n");
    else if (strstr(cmd, "bluetoothctl info"))
    {
        for (i = 0; i < sizeof(sim_dev)/sizeof(sim_dev[0]); i++)
            if (!strcmp(sim_dev[i].mac, mac))
                snprintf(sim_out, sizeof(sim_out), "\tName: %s\n", sim_dev[i].name);
    }
    else if (strstr(cmd, "power"))
        strcpy(sim_out, "Changing power succeeded\n");
    else if (strstr(cmd, "bluetoothctl connect"))
    {
        snprintf(sim_link, sizeof(sim_link), "%s", mac);
        strcpy(sim_out, "Connection successful\n");
    }
    else if (strstr(cmd, "bluetoothctl disconnect"))
        sim_link[0] = '\0';
    else if (strstr(cmd, "bluetoothctl pair") || strstr(cmd, "bluetoothctl remove"))
    {
        for (i = 0; i < sizeof(sim_dev)/sizeof(sim_dev[0]); i++)
            if (!strcmp(sim_dev[i].mac, mac))
                sim_dev[i].paired = strstr(cmd, "pair") != NULL;
        strcpy(sim_out, "Pairing successful\nhas been removed\n");
    }
    else if (strstr(cmd, "bluealsa-cli codec"))
        strcpy(sim_out, "ok\n");
    return fmemopen(sim_out, strlen(sim_out) + 1, "r");
}
#define bt_pclose fclose

static int bt_acl_count(void)
{
    return sim_link[0] ? 1 : 0;
}

#define bt_find_input_node(name) ((void)(name), -1)
#define bt_scan_open() fopen("/dev/null", "w")
#define bt_scan_close fclose
#else
/* popen() and system() without fork(). The player's glibc forks all of
 * Rockbox for them, and once the audio buffer has filled the kernel can
 * refuse that (ENOMEM): Wi-Fi and Bluetooth then run nothing at all until
 * a restart. A vfork() child borrows our memory until it execs. The child
 * only calls dup2(), fcntl(), alarm(), setpriority(), execl() and _exit(). */
static pid_t spawn_pid[1024];   /* by the fd hiby_popen() hands out */

/* Debug toggle while Wi-Fi and Bluetooth are broken in v0.39.5, the first
 * build with these: an empty rockbox-spawn-fork on the card puts back
 * libc's popen() and system(), so one flash tells the two apart. Read
 * once, at the first command. Remove before the PR is ready. */
#define SPAWN_FORK_FILE PIVOT_ROOT "/rockbox-spawn-fork"

static bool spawn_forks(void)
{
    static int forks = -1;

    if (forks < 0)
    {
        forks = access(SPAWN_FORK_FILE, F_OK) == 0;
        hiby_debug_log("spawn: %s", forks ? "fork (libc)" : "vfork");
    }
    return forks;
}

/* in and out for its stdin and stdout, or -1. With secs it is killed when
 * it takes longer (SIGALRM; an alarm outlives exec, not fork, so only what
 * cmd execs): bluetoothctl waits for ever for a bluetoothd that is gone.
 * It also gives way to the audio and the screen, as would a daemon it
 * started, so none is started with it. */
static pid_t hiby_spawn(const char *cmd, int in, int out, int secs)
{
    pid_t pid = vfork();

    if (pid == 0)
    {
        if (in == 0 || out == 1)
            fcntl(in == 0 ? in : out, F_SETFD, 0);
        if (in > 0)
            dup2(in, 0);
        if (out >= 0 && out != 1)
            dup2(out, 1);
        alarm(secs);
        if (secs)
            setpriority(PRIO_PROCESS, 0, 10);
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    if (pid < 0)
    {
        /* up to a Wi-Fi password, if it sets one */
        const char *psk = strstr(cmd, " psk ");
        hiby_debug_log("spawn failed (%s): %.*s", strerror(errno),
                       psk ? (int)(psk - cmd) + 4 : (int)strlen(cmd), cmd);
    }
    return pid;
}

static int hiby_wait(pid_t pid)
{
    int status;

    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR)
        {
            hiby_debug_log("spawn: wait %d failed (%s)", (int)pid,
                           strerror(errno));
            return -1;
        }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 127)
        hiby_debug_log("spawn: %d exited 127 (no shell?)", (int)pid);
    return status;
}

int hiby_system(const char *cmd)
{
    pid_t pid;

    if (spawn_forks())
        return system(cmd);
    pid = hiby_spawn(cmd, -1, -1, 0);
    return pid < 0 ? -1 : hiby_wait(pid);
}

static FILE *spawn_popen(const char *cmd, const char *mode, int secs)
{
    int p[2], mine, theirs;
    bool rd = mode[0] == 'r';
    pid_t pid;
    FILE *fp;

    if (spawn_forks())
        return popen(cmd, mode);
    if (pipe(p) < 0)
        return NULL;
    mine = rd ? p[0] : p[1];
    theirs = rd ? p[1] : p[0];
    /* neither end into other children: daemons started later would hold
       the pipe open */
    fcntl(mine, F_SETFD, FD_CLOEXEC);
    fcntl(theirs, F_SETFD, FD_CLOEXEC);
    if (mine >= (int)ARRAYLEN(spawn_pid)
        || (pid = hiby_spawn(cmd, rd ? -1 : theirs, rd ? theirs : -1, secs)) < 0)
    {
        close(p[0]);
        close(p[1]);
        return NULL;
    }
    close(theirs);
    fp = fdopen(mine, mode);
    if (!fp)
    {
        close(mine);
        hiby_wait(pid);
        return NULL;
    }
    spawn_pid[mine] = pid;
    return fp;
}

FILE *hiby_popen(const char *cmd, const char *mode)
{
    return spawn_popen(cmd, mode, 0);
}

int hiby_pclose(FILE *fp)
{
    pid_t pid;

    if (spawn_forks())
        return pclose(fp);
    pid = spawn_pid[fileno(fp)];

    fclose(fp);
    return hiby_wait(pid);
}

/* An interactive bluetoothctl that was told to go: two seconds for it */
static void bt_reap(pid_t pid)
{
    for (int i = 0; i < 20; i++)
    {
        if (waitpid(pid, NULL, WNOHANG) != 0)
            return;
        usleep(100000);
    }
    hiby_debug_log("bt: bluetoothctl %d stuck, killed", (int)pid);
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
}

/* Longer than a command takes; a connect that does goes on without it */
#define BT_CMD_SECS 10
#define bt_popen(cmd) spawn_popen(cmd, "r", BT_CMD_SECS)
#define bt_pclose hiby_pclose
#define bt_scan_open() hiby_popen("exec bluetoothctl >/dev/null 2>&1", "w")

static void bt_scan_close(FILE *fp)
{
    pid_t pid = spawn_pid[fileno(fp)];

    if (spawn_forks())
    {
        pclose(fp);
        return;
    }
    fclose(fp);
    bt_reap(pid);
}

/* One /sys/class/bluetooth/hci0:<handle> per link, audio or not: no fork.
 * Listed by hand: glob() needs glibc 2.27, newer than the player's, and
 * opendir() here is Rockbox's own */
static int bt_acl_count(void)
{
    char buf[1024];
    int fd = open("/sys/class/bluetooth", O_RDONLY);
    int n = 0, len, i;

    if (fd < 0)
        return 0;
    /* struct linux_dirent64: reclen at 16, name at 19 */
    while ((len = syscall(SYS_getdents64, fd, buf, sizeof(buf))) > 0)
        for (i = 0; i < len; i += *(unsigned short *)(buf + i + 16))
            if (!strncmp(buf + i + 19, "hci0:", 5))
                n++;
    close(fd);
    return n;
}
#endif

/* Run cmd; true if its output has want in it (any output, for NULL) */
static bool bt_cmd(const char *cmd, const char *want)
{
    char line[256];
    bool found = false;
    FILE *fp = bt_popen(cmd);

    if (!fp)
        return false;
    while (fgets(line, sizeof(line), fp))
    {
        hiby_debug_log("  %s", line);
        if (!found && (want ? strstr(line, want) != NULL : line[0] != '\0'))
            found = true;
    }
    bt_pclose(fp);
    hiby_debug_log("bt: %s -> %d", cmd, found);
    return found;
}

static bool bt_ctl(const char *verb, const char *mac, const char *want)
{
    char cmd[96];
    snprintf(cmd, sizeof(cmd), "exec bluetoothctl %s %s 2>&1", verb, mac ? mac : "");
    return bt_cmd(cmd, want);
}

/* The headset's PCM, or with rx the one a sender plays into */
static void bt_pcm_path(const char *mac, char *path, size_t len, bool rx)
{
    char u[18];
    int i;
    for (i = 0; i < 17 && mac[i]; i++)
        u[i] = mac[i] == ':' ? '_' : mac[i];
    u[i] = '\0';
    snprintf(path, len, "/org/bluealsa/hci0/dev_%s/%s", u,
             rx ? "a2dpsnk/source" : "a2dpsrc/sink");
}

/* The device in a bluealsa PCM path, from its "/dev_" on */
static void bt_path_mac(const char *p, char *mac)
{
    for (int i = 0; i < 17; i++)
        mac[i] = p[5 + i] == '_' ? ':' : toupper((unsigned char)p[5 + i]);
    mac[17] = '\0';
}

/* The headset bluealsa has an A2DP sink for, "" if none, and in rx (when
 * asked) the sender it has an A2DP source from. False when bluealsa did
 * not answer - busy streaming, say - which says nothing about either. */
static bool bt_sink_mac(char *mac, char *rx)
{
    char line[256];
    FILE *fp = bt_popen("bluealsa-cli list-pcms 2>/dev/null; echo rc=$?");
    bool answered = false;
    char *p;

    mac[0] = '\0';
    if (rx)
        rx[0] = '\0';
    while (fp && fgets(line, sizeof(line), fp))
    {
        if (!strncmp(line, "rc=0", 4))
            answered = true;
        if (!(p = strstr(line, "/dev_")) || strlen(p) < 5 + 17)
            continue;
        if (!mac[0] && strstr(line, "/a2dpsrc/sink"))
            bt_path_mac(p, mac);
        else if (rx && !rx[0] && strstr(line, "/a2dpsnk/source"))
            bt_path_mac(p, rx);
    }
    if (fp)
        bt_pclose(fp);
    return answered;
}

/* Until bluealsa has the headset's PCM, or with rx the sender's */
static bool bt_wait_sink(const char *mac, bool rx, int ms)
{
    char now[18], from[18];
    for (; ms > 0; ms -= 250)
    {
        bt_sink_mac(now, from);
        if (!strcmp(rx ? from : now, mac))
            return true;
        usleep(250000);
    }
    return false;
}

/* ---------------------------------------------------------- worker state */

static void bt_changed(void)
{
    bt_gen++;
}

static void bt_set_msg(int lang_id)
{
    pthread_mutex_lock(&bt_mtx);
    bt.msg = lang_id;
    pthread_mutex_unlock(&bt_mtx);
    bt_changed();
}

static struct bt_device *bt_find(struct bt_device *devs, int count, const char *mac)
{
    for (int i = 0; i < count; i++)
        if (!strcasecmp(devs[i].mac, mac))
            return &devs[i];
    return NULL;
}

static void bt_save_last(const char *mac)
{
    FILE *fp;

    pthread_mutex_lock(&bt_mtx);
    snprintf(bt.last, sizeof(bt.last), "%s", mac);
    pthread_mutex_unlock(&bt_mtx);
    if (!mac[0])
    {
        unlink(BT_LAST_FILE);
        return;
    }
    fp = fopen(BT_LAST_FILE, "w");
    if (fp)
    {
        fputs(mac, fp);
        fclose(fp);
    }
}

static void bt_load_last(void)
{
    FILE *fp = fopen(BT_LAST_FILE, "r");
    char mac[18] = "";

    if (fp)
    {
        if (fgets(mac, sizeof(mac), fp) && strlen(mac) != 17)
            mac[0] = '\0';
        fclose(fp);
    }
    snprintf(bt.last, sizeof(bt.last), "%s", mac);
}

/* Add "Device <mac> <name>" lines from cmd to devs */
static int bt_parse_devices(const char *cmd, struct bt_device *devs, int count,
                            bool paired)
{
    char line[256];
    FILE *fp = bt_popen(cmd);

    while (fp && fgets(line, sizeof(line), fp) && count < BT_MAX_DEVICES)
    {
        char *p = strstr(line, "Device ");
        struct bt_device *d;

        char *name, *tag = strchr(line, ']');

        /* "[CHG] Device <mac> RSSI: ..." and the like are events; one in
           the paired list made a stranger paired, and trusted. The tag has
           colour codes inside, so only its bracket is looked for */
        if (!p || (tag && tag < p) || strlen(p) < 7 + 17 || p[7 + 2] != ':')
            continue;
        p += 7;
        name = p[17] ? p + 18 : p + 17;
        p[17] = '\0';
        name[strcspn(name, "\r\n")] = '\0';
        d = bt_find(devs, count, p);
        if (!d)
        {
            /* unnamed ones (BLE beacons mostly) are named after their MAC */
            if (!paired && (!*name || (strlen(name) == 17 && name[2] == '-')))
                continue;
            d = &devs[count++];
            snprintf(d->mac, sizeof(d->mac), "%s", p);
            snprintf(d->name, sizeof(d->name), "%s", *name ? name : p);
            d->paired = false;
            d->battery = -1;
        }
        d->paired |= paired;
    }
    if (fp)
        bt_pclose(fp);
    return count;
}

static int bt_device_cmp(const void *a, const void *b)
{
    const struct bt_device *da = a, *db = b;
    if (da->paired != db->paired)
        return da->paired ? -1 : 1;
    return strcasecmp(da->name, db->name);
}

/* Paired ones (BlueZ 5.65 renamed the command), then what discovery saw */
static void bt_refresh_devices(void)
{
    static struct bt_device devs[BT_MAX_DEVICES];
    char trust[BT_MAX_DEVICES][18];
    int count, ntrust = 0;

    memset(devs, 0, sizeof(devs));  /* compared whole, padding too */
    count = bt_parse_devices("exec bluetoothctl paired-devices 2>&1", devs, 0, true);
    if (!count)
        count = bt_parse_devices("exec bluetoothctl devices Paired 2>&1", devs, 0, true);
    count = bt_parse_devices("exec bluetoothctl devices 2>/dev/null", devs, count, false);
    qsort(devs, count, sizeof(devs[0]), bt_device_cmp);

    pthread_mutex_lock(&bt_mtx);
    for (int i = 0; i < count; i++)
    {
        struct bt_device *old = bt_find(bt.dev, bt.count, devs[i].mac);
        if (old)
            devs[i].battery = old->battery;
        /* paired from the PC's side: trusted, or it is asked about every
           time it connects, and nothing answers once the screen closes */
        if (bt_rx_on && devs[i].paired && (!old || !old->paired))
            strcpy(trust[ntrust++], devs[i].mac);
    }
    if (count != bt.count || memcmp(devs, bt.dev, count * sizeof(devs[0])))
    {
        memcpy(bt.dev, devs, count * sizeof(devs[0]));
        bt.count = count;
        bt_changed();
    }
    pthread_mutex_unlock(&bt_mtx);
    while (ntrust)
        bt_ctl("trust", trust[--ntrust], NULL);
}

/* Codec, sample rate and battery of the connected headset */
static void bt_refresh_info(const char *mac)
{
    char cmd[128], path[64], line[256];
    char codec[BT_CODEC_LEN] = "";
    char codecs[BT_MAX_CODECS][BT_CODEC_LEN];
    int ncodecs = 0, rate = 0, battery = -1;
    FILE *fp;
    char *p, *save;

    bt_pcm_path(mac, path, sizeof(path), false);
    snprintf(cmd, sizeof(cmd), "exec bluealsa-cli info '%s' 2>/dev/null", path);
    fp = bt_popen(cmd);
    while (fp && fgets(line, sizeof(line), fp))
    {
        line[strcspn(line, "\r\n")] = '\0';
        if (!strncmp(line, "Selected codec:", 15))
            sscanf(line + 15, "%15s", codec);
        else if (!strncmp(line, "Sampling:", 9) || !strncmp(line, "Rate:", 5))
            rate = atoi(strchr(line, ':') + 1);
        else if (!strncmp(line, "Available codecs:", 17))
            for (p = strtok_r(line + 17, " \t", &save); p && ncodecs < BT_MAX_CODECS;
                 p = strtok_r(NULL, " \t", &save))
                snprintf(codecs[ncodecs++], BT_CODEC_LEN, "%s", p);
    }
    if (fp)
        bt_pclose(fp);

    /* "Battery Percentage: 0x50 (80)", where BlueZ knows it */
    snprintf(cmd, sizeof(cmd), "exec bluetoothctl info %s 2>/dev/null", mac);
    fp = bt_popen(cmd);
    while (fp && fgets(line, sizeof(line), fp))
        if ((p = strstr(line, "Battery Percentage:")) && (p = strchr(p, '(')))
            battery = atoi(p + 1);
    if (fp)
        bt_pclose(fp);

    pthread_mutex_lock(&bt_mtx);
    if (codec[0])
        snprintf(bt.codec, sizeof(bt.codec), "%s", codec);
    if (ncodecs)
    {
        memcpy(bt.codecs, codecs, sizeof(codecs));
        bt.ncodecs = ncodecs;
    }
    bt.rate = rate;
    struct bt_device *d = bt_find(bt.dev, bt.count, mac);
    if (d)
        d->battery = battery;
    pthread_mutex_unlock(&bt_mtx);
    bt_changed();
}

#ifndef SIMULATOR
/* BlueZ's AVRCP uinput node for the headset: the one with its name
 * (BlueZ names it after the device), else the newest dynamic one */
static int bt_find_input_node(const char *name)
{
    char line[256];
    int node = -1, best = -1, n;
    bool named = false;
    FILE *fp = fopen("/proc/bus/input/devices", "r");

    while (fp && fgets(line, sizeof(line), fp))
    {
        if (!strncmp(line, "N: Name=", 8))
            named = name[0] && strstr(line, name);
        else if (!strncmp(line, "H: Handlers=", 12) && strstr(line, "event")
                 && (n = atoi(strstr(line, "event") + 5)) >= BT_FIRST_DYNAMIC_NODE)
        {
            if (named)
                node = n;
            if (n > best)
                best = n;
        }
    }
    if (fp)
        fclose(fp);
    return node >= 0 ? node : best;
}
#endif

static void bt_set_link(const char *mac)
{
    pthread_mutex_lock(&bt_mtx);
    bool changed = strcmp(bt.link, mac) != 0;
    snprintf(bt.link, sizeof(bt.link), "%s", mac);
    pthread_mutex_unlock(&bt_mtx);
    if (!changed)
        return;
    hiby_debug_log("bt: link %s", mac[0] ? mac : "none");
    bt_linked = mac[0] != '\0';
    bt_input_node = -1;
    bt_link_gen++;
    bt_changed();
    if (mac[0])
    {
        bt_save_last(mac);
        bt_refresh_info(mac);
#ifndef SIMULATOR
        hiby_bt_mixer_full();
#endif
    }
}

/* ------------------------------------------------- the sender's player */

/* BlueZ's objects for the sender: its AVRCP player (MediaPlayer1) and its
 * A2DP transport, whose Volume is the sender's slider. bluetoothctl here
 * has no player menu, so they are reached with dbus-send. Worker only. */
static char rx_player[112], rx_fd[112];
static long rx_next_poll;

#define BT_DBUS "dbus-send --system --print-reply --dest=org.bluez "

static void bt_rx_paths(const char *mac)
{
    char cmd[192], line[96], u[18], *p;
    FILE *fp;
    int i;

    for (i = 0; i < 17 && mac[i]; i++)
        u[i] = mac[i] == ':' ? '_' : mac[i];
    u[i] = '\0';
    snprintf(cmd, sizeof(cmd), BT_DBUS "/ org.freedesktop.DBus.ObjectManager"
             ".GetManagedObjects 2>/dev/null | grep -o 'dev_%s/[a-z]*[0-9]*'", u);
    fp = bt_popen(cmd);
    while (fp && fgets(line, sizeof(line), fp))
    {
        line[strcspn(line, "\n")] = '\0';
        if (!(p = strchr(line, '/')))
            continue;
        p++;
        if (!strncmp(p, "player", 6) && !rx_player[0])
            snprintf(rx_player, sizeof(rx_player), "/org/bluez/hci0/%s", line);
        else if (!strncmp(p, "fd", 2) && !rx_fd[0])
            snprintf(rx_fd, sizeof(rx_fd), "/org/bluez/hci0/%s", line);
    }
    if (fp)
        bt_pclose(fp);
    hiby_debug_log("bt: sender player '%s', transport '%s'", rx_player, rx_fd);

    if (bt.rx_name[0])
        return;
    snprintf(cmd, sizeof(cmd), "exec bluetoothctl info %s 2>/dev/null", mac);
    fp = bt_popen(cmd);
    while (fp && fgets(line, sizeof(line), fp))
        if ((p = strstr(line, "Name: ")))
        {
            p[6 + strcspn(p + 6, "\n")] = '\0';
            pthread_mutex_lock(&bt_mtx);
            snprintf(bt.rx_name, sizeof(bt.rx_name), "%s", p + 6);
            pthread_mutex_unlock(&bt_mtx);
            break;
        }
    if (fp)
        bt_pclose(fp);
}

/* dbus-send --print-reply's dump of the player's properties, then of the
 * transport's Volume: a key line (string "Title") and, a line on, its
 * value (variant string "..." or variant uint32 N) */
static bool bt_rx_parse(FILE *fp, struct bt_now *np)
{
    char line[256], key[16] = "", *v, *q, *end;
    bool player = false;

    while (fgets(line, sizeof(line), fp))
    {
        if (!strncmp(line, "method return", 13))
        {
            key[0] = '\0';
            continue;
        }
        if (!(v = strstr(line, "variant")))
        {
            if ((q = strstr(line, "string \"")))
                snprintf(key, sizeof(key), "%.*s", (int)strcspn(q + 8, "\""), q + 8);
            continue;
        }
        if ((q = strstr(v, "string \"")) && (end = strrchr(q + 8, '"')))
        {
            *end = '\0';
            q += 8;
            if (!strcmp(key, "Status"))
            {
                player = true;
                np->status = !strcmp(q, "paused") ? 2 :
                             !strcmp(q, "stopped") || !strcmp(q, "error") ? 0 : 1;
            }
            else if (!strcmp(key, "Title"))
                snprintf(np->title, sizeof(np->title), "%s", q);
            else if (!strcmp(key, "Artist"))
                snprintf(np->artist, sizeof(np->artist), "%s", q);
            else if (!strcmp(key, "Album"))
                snprintf(np->album, sizeof(np->album), "%s", q);
        }
        else if ((q = strstr(v, "uint")) && (q = strchr(q, ' ')))
        {
            unsigned long n = strtoul(q, NULL, 10);
            if (!strcmp(key, "Position"))
                np->pos = n;
            else if (!strcmp(key, "Duration"))
                np->dur = n;
            else if (!key[0])
                np->vol = n;
        }
    }
    return player;
}

/* What the UI asked of the sender, then what it is playing now: every
 * couple of seconds, at once after a command */
static void bt_rx_service(const char *mac)
{
    char cmd[512], ctl[12];
    struct bt_now np = { .vol = -1 };
    FILE *fp;

    pthread_mutex_lock(&bt_mtx);
    snprintf(ctl, sizeof(ctl), "%s", bt.rx_cmd);
    bt.rx_cmd[0] = '\0';
    pthread_mutex_unlock(&bt_mtx);

    if (!ctl[0] && TIME_BEFORE(current_tick, rx_next_poll))
        return;
    /* a sender with no player (nothing that reports to it playing) is
       looked for again now and then, not every time */
    if (!rx_player[0] || !rx_fd[0])
        bt_rx_paths(mac);
    rx_next_poll = current_tick + (rx_player[0] ? 2*HZ : 10*HZ);
    if (ctl[0] && rx_player[0])
    {
        snprintf(cmd, sizeof(cmd), BT_DBUS "%s org.bluez.MediaPlayer1.%s 2>&1",
                 rx_player, ctl);
        bt_cmd(cmd, NULL);
    }

    snprintf(cmd, sizeof(cmd),
             BT_DBUS "%s org.freedesktop.DBus.Properties.GetAll string:org.bluez.MediaPlayer1 2>&1; "
             BT_DBUS "%s org.freedesktop.DBus.Properties.Get string:org.bluez.MediaTransport1 string:Volume 2>&1",
             rx_player[0] ? rx_player : "/", rx_fd[0] ? rx_fd : "/");
    if (!(fp = bt_popen(cmd)))
        return;
    /* no player, or it went (the sender's app closed): find it next time */
    if (!bt_rx_parse(fp, &np))
        rx_player[0] = '\0';
    bt_pclose(fp);
    np.at = current_tick;

    pthread_mutex_lock(&bt_mtx);
    bt.now = np;
    pthread_mutex_unlock(&bt_mtx);
    /* no bt_changed(): the skin asks for it, the lists do not show it */
}

static void bt_set_rx(const char *mac)
{
    pthread_mutex_lock(&bt_mtx);
    bool changed = strcmp(bt.rx, mac) != 0;
    snprintf(bt.rx, sizeof(bt.rx), "%s", mac);
    if (changed)
    {
        memset(&bt.now, 0, sizeof(bt.now));
        bt.now.vol = -1;
        bt.rx_name[0] = '\0';
    }
    pthread_mutex_unlock(&bt_mtx);
    if (!changed)
        return;
    rx_player[0] = rx_fd[0] = '\0';
    rx_next_poll = current_tick;
    hiby_debug_log("bt: receiving from %s", mac[0] ? mac : "none");
    if (mac[0])
    {
        /* the sender's volume (its slider, sent over AVRCP) is applied by
           bluealsa to what it hands us, not left for us to map */
        char cmd[128], path[64];
        bt_pcm_path(mac, path, sizeof(path), true);
        snprintf(cmd, sizeof(cmd), "bluealsa-cli soft-volume '%s' on 2>&1", path);
        bt_cmd(cmd, NULL);
    }
    bt_rx_linked = mac[0] != '\0';
    bt_rx_gen++;
    bt_changed();
}

/* ------------------------------------------------------------ pairing */

#ifdef SIMULATOR
#define bt_pair(mac) bt_ctl("pair", mac, "Pairing successful")
#else
static void bt_say(int fd, const char *s)
{
    if (write(fd, s, strlen(s)) < 0)
        hiby_debug_log("bt: pair pipe closed");
}

/* An interactive bluetoothctl with an agent, so a headset that asks for a
 * PIN gets 0000 and a device that shows a code has it confirmed here.
 * Prompts end without a newline, so the output is read as it comes. */
static bool bt_pair(const char *mac)
{
    int in[2], out[2];
    char buf[1024];
    size_t len = 0;
    bool ok = false, again = false;
    pid_t pid;
    long end;

    if (pipe(in) < 0)
        return false;
    if (pipe(out) < 0)
    {
        close(in[0]);
        close(in[1]);
        return false;
    }
    for (int i = 0; i < 2; i++)
    {
        fcntl(in[i], F_SETFD, FD_CLOEXEC);
        fcntl(out[i], F_SETFD, FD_CLOEXEC);
    }
    /* hiby_spawn(), as everything here: a fork() of all of Rockbox was
       refused once it had played for a while, and nothing paired until a
       restart */
    pid = hiby_spawn("exec bluetoothctl 2>&1", in[0], out[1], 0);
    close(in[0]);
    close(out[1]);
    if (pid < 0)
    {
        close(in[1]);
        close(out[0]);
        return false;
    }

    snprintf(buf, sizeof(buf), "agent DisplayYesNo\ndefault-agent\npair %s\n", mac);
    bt_say(in[1], buf);
    end = current_tick + 30*HZ;
    while (TIME_BEFORE(current_tick, end))
    {
        struct pollfd pfd = { out[0], POLLIN, 0 };
        ssize_t n;

        if (poll(&pfd, 1, 500) <= 0)
            continue;
        if (len >= sizeof(buf) - 1)
            len = 0;
        n = read(out[0], buf + len, sizeof(buf) - 1 - len);
        if (n <= 0)
            break;
        len += n;
        buf[len] = '\0';
        hiby_debug_log("  pair: %s", buf + len - n);

        if (strstr(buf, "Pairing successful") || strstr(buf, "AlreadyExists"))
        {
            ok = true;
            break;
        }
        /* a headset can miss the first call */
        if (!again && strstr(buf, "ConnectionAttemptFailed"))
        {
            again = true;
            snprintf(buf, sizeof(buf), "pair %s\n", mac);
            bt_say(in[1], buf);
        }
        else if (strstr(buf, "Failed to pair") || strstr(buf, "not available"))
            break;
        else if (strstr(buf, "PIN code"))
            bt_say(in[1], "0000\n");
        /* the whole prompt: the code can come in a later read */
        else if (strstr(buf, "Confirm passkey") && strstr(buf, "(yes/no)"))
        {
            char *p = strstr(buf, "Confirm passkey") + 15;
            int wait;

            pthread_mutex_lock(&bt_mtx);
            sscanf(p, "%7s", bt.passkey);
            bt.answer = -1;
            pthread_mutex_unlock(&bt_mtx);
            bt_changed();
            for (wait = 0; wait < 30000 && bt.answer < 0; wait += 100)
                usleep(100000);
            pthread_mutex_lock(&bt_mtx);
            bt_say(in[1], bt.answer > 0 ? "yes\n" : "no\n");
            bt.passkey[0] = '\0';
            pthread_mutex_unlock(&bt_mtx);
            bt_changed();
            end = current_tick + 30*HZ;
        }
        else if (strstr(buf, "(yes/no)"))
            bt_say(in[1], "yes\n");   /* authorize: the user picked it */
        else
            continue;
        len = 0;
    }
    bt_say(in[1], "quit\n");
    close(in[1]);
    close(out[0]);
    bt_reap(pid);
    return ok;
}
#endif

/* ----------------------------------------------------------------- jobs */

static void bt_set_receive(bool on);

/* A PC or phone: it plays to us. Going by its icon (its class of device):
 * a Windows PC lists Audio Sink beside Audio Source, so its UUIDs do not
 * tell it from a headset that can also send */
static bool bt_is_sender(const char *mac)
{
    return bt_ctl("info", mac, "Icon: computer") || bt_ctl("info", mac, "Icon: phone");
}

static void bt_connect(const char *mac, bool quiet)
{
    struct bt_device *d;
    bool paired, sender = false;
    char link[18];

    pthread_mutex_lock(&bt_mtx);
    snprintf(bt.busy, sizeof(bt.busy), "%s", mac);
    d = bt_find(bt.dev, bt.count, mac);
    paired = !d || d->paired;   /* the last device is not listed at boot */
    bt.pairing = !paired;
    snprintf(link, sizeof(link), "%s", bt.link);
    pthread_mutex_unlock(&bt_mtx);
    bt_changed();

    if (!paired && !bt_pair(mac))
    {
        if (!quiet)
            bt_set_msg(LANG_BT_PAIR_FAILED);
    }
    else
    {
        bt.pairing = false;
        bt_changed();
        sender = bt_is_sender(mac);
        /* one headset at a time; a sender plays beside it */
        if (!sender && link[0] && strcmp(link, mac))
            bt_ctl("disconnect", link, NULL);
        /* a sender needs bluealsa's a2dp-sink: picking one turns it on */
        if (sender && !bt_rx_on)
            bt_set_receive(true);
        bt_ctl("trust", mac, NULL);
        /* a headset can miss the first call */
        if (!bt_ctl("connect", mac, "Connection successful") && !quiet
            && !bt_wait_sink(mac, sender, 2000))
            bt_ctl("connect", mac, NULL);
        if (!bt_wait_sink(mac, sender, 8000))
        {
            if (!quiet)
                bt_set_msg(LANG_BT_CONNECT_FAILED);
        }
        else if (sender)
            bt_set_rx(mac);
        else
            bt_set_link(mac);
        if (!paired)
            bt_refresh_devices();
    }
    /* the UI took the PCM off the headset to connect: a sender leaves the
       headset where it was, so put it back */
    if (sender)
        bt_link_gen++;

    pthread_mutex_lock(&bt_mtx);
    bt.busy[0] = '\0';
    pthread_mutex_unlock(&bt_mtx);
    bt_changed();
}

/* Back to the last headset, like a phone */
static void bt_reconnect(void)
{
    char mac[18];

    bt_sink_mac(mac, NULL);
    if (mac[0])
        bt_set_link(mac);
    else if (bt.last[0])
    {
        snprintf(mac, sizeof(mac), "%s", bt.last);
        bt_connect(mac, true);
    }
}

/* bluealsa again, as it was started (bt_resume, or HiBy's bt_init) but for
 * its profiles: a2dp-source always, a2dp-sink too to receive. HiBy's own
 * bluealsa_profile script runs one or the other; one daemon does both.
 * Every PCM it had goes with it. */
static void bt_restart_bluealsa(bool rx)
{
    char cmd[384], mac[18];
    int i;

    snprintf(cmd, sizeof(cmd),
             "p=$(pidof bluealsa); [ -n \"$p\" ] || exit 1; "
             "a=$(tr '\\0' ' ' </proc/$p/cmdline | sed 's/ -p [^ ]*//g'); "
             "kill $p; for i in 1 2 3 4 5 6 7 8 9 10; do kill -0 $p 2>/dev/null || break; { usleep 200000 || sleep 1; } 2>/dev/null; done; "
             "$a -p a2dp-source%s </dev/null >/dev/null 2>&1 &",
             rx ? " -p a2dp-sink" : "");
    bt_set_link("");
    bt_set_rx("");
#ifndef SIMULATOR
    hiby_debug_log("bt: restarting bluealsa, receive %d", rx);
    hiby_system(cmd);
#endif
    for (i = 0; i < 40 && !bt_sink_mac(mac, NULL); i++)
        usleep(100000);
}

static void bt_set_receive(bool on)
{
    FILE *fp;

    bt_rx_on = on;
    bt_changed();
    if (on && (fp = fopen(BT_RX_FILE, "a")))
        fclose(fp);
    else if (!on)
        unlink(BT_RX_FILE);
    if (bt_power == BT_ON)
        bt_restart_bluealsa(on);
    /* done as far as the screen goes: the headset reconnects on its own */
    bt_rx_switching = RX_SETTLED;
    bt_changed();
    if (bt_power == BT_ON)
        bt_reconnect();
}

/* bluetoothd can still be settling: keep asking */
static bool bt_radio_on(void)
{
    long end = current_tick + 15*HZ;

    while (!bt_ctl("power", "on", "succeeded"))
    {
        if (TIME_AFTER(current_tick, end))
            return false;
        usleep(1000000);
    }
    return true;
}

static void bt_power_on(void)
{
    FILE *fp;
    int i;
    bool on;

    bt_power = BT_STARTING;
    bt_changed();
#ifndef SIMULATOR
    bool wifi = false;

    /* the stock bootloader suspends the stack: services gone, driver out */
    if (access(BT_HCI, F_OK) != 0)
    {
        wifi = hiby_wifi_pause();
        hiby_system("/usr/bin/bt_resume >/dev/null 2>&1");
    }
#endif
    /* HiBy's bt_init brings the stack up at boot and leaves it off */
    for (i = 0; i < 30 && bt_cmd("pgrep -f '[b]t_init'", NULL); i++)
        usleep(1000000);
    on = bt_radio_on();
#ifndef SIMULATOR
    if (!on)
    {
        /* bluetoothd hung or gone, or the radio wedged: the stack down and
           up again, which used to take a restart of the player */
        hiby_debug_log("bt: no answer, starting the stack again");
        if (!wifi)
            wifi = hiby_wifi_pause();
        hiby_system("/usr/bin/bt_suspend >/dev/null 2>&1; "
                    "/usr/bin/bt_resume >/dev/null 2>&1");
        on = bt_radio_on();
    }
    if (wifi)
        hiby_wifi_resume();
#endif
    if (!on)
    {
        /* why, in the log */
        bt_cmd("{ rfkill list; hciconfig -a; ps | grep -E '[b]lue|[p]atchram|[d]bus'; "
               "ls /sys/class/bluetooth; dmesg | tail -n 30; } 2>&1", NULL);
        bt_power = BT_OFF;
        bt_set_msg(LANG_BT_UNAVAILABLE);
        return;
    }
    fp = fopen(BT_BOOT_FILE, "a");
    if (fp)
        fclose(fp);
    bt_power = BT_ON;
    bt_changed();
    /* HiBy's brcm_patchram_plus spins for as long as Bluetooth is up, half
     * the CPU. Stopped (as it was for a while) the radio found and paired
     * nothing, so it runs, but only when nothing else wants the CPU. */
#ifndef SIMULATOR
    if ((fp = hiby_popen("pidof brcm_patchram_plus", "r")))
    {
        while (fscanf(fp, "%d", &i) == 1)
        {
            kill(i, SIGCONT);
            setpriority(PRIO_PROCESS, i, 19);
        }
        hiby_pclose(fp);
    }
#endif
    if (bt_rx_on)
        bt_restart_bluealsa(true);
    bt_reconnect();
    /* strangers a build before this one trusted by mistake (see
       bt_parse_devices()): bluetoothd keeps those, and lists them for ever */
    bt_cmd("{ for m in $(bluetoothctl devices | sed -n 's/^Device \\([0-9A-F:]*\\) .*/\\1/p'); do "
           "bluetoothctl info $m | grep -q 'Paired: no' && bluetoothctl remove $m; "
           "done; } </dev/null >/dev/null 2>&1", NULL);
}

static void bt_power_off(void)
{
    bt_ctl("power", "off", NULL);
    unlink(BT_BOOT_FILE);
    bt_power = BT_OFF;
    bt_set_link("");
    bt_set_rx("");
}

static void bt_forget(const char *mac)
{
    if (!strcmp(bt.link, mac))
        bt_ctl("disconnect", mac, NULL);
    bt_ctl("remove", mac, NULL);
    if (!strcmp(bt.last, mac))
        bt_save_last("");
}

static void bt_set_codec(const char *mac, const char *codec)
{
    char cmd[128], path[64];

    bt_pcm_path(mac, path, sizeof(path), false);
    snprintf(cmd, sizeof(cmd), "bluealsa-cli codec '%s' %s 2>&1; echo rc=$?", path, codec);
    if (bt_cmd(cmd, "rc=0") && bt_wait_sink(mac, false, 6000))
    {
        /* asking bluealsa straight after a switch can hang it: trust it */
        pthread_mutex_lock(&bt_mtx);
        snprintf(bt.codec, sizeof(bt.codec), "%s", codec);
        pthread_mutex_unlock(&bt_mtx);
    }
    else
        bt_set_msg(LANG_BT_CODEC_CHANGE_FAILED);
    /* the UI took the PCM off the headset for the switch: back on it */
    bt_link_gen++;
    bt_changed();
}

static void bt_run_job(enum bt_job job, const char *mac, const char *arg)
{
    hiby_debug_log("bt: job %d %s %s", job, mac, arg);
    switch (job)
    {
        case BT_JOB_ON:
            bt_power_on();
            break;
        case BT_JOB_OFF:
            bt_power_off();
            break;
        case BT_JOB_CONNECT:
            bt_connect(mac, false);
            break;
        case BT_JOB_DISCONNECT:
            bt_ctl("disconnect", mac, NULL);
            break;
        case BT_JOB_FORGET:
            bt_forget(mac);
            bt_refresh_devices();
            break;
        case BT_JOB_FORGET_ALL:
            for (int i = bt.count - 1; i >= 0; i--)
                if (bt.dev[i].paired)
                    bt_forget(bt.dev[i].mac);
            bt_refresh_devices();
            break;
        case BT_JOB_CODEC:
            bt_set_codec(mac, arg);
            break;
        case BT_JOB_RECEIVE:
            bt_set_receive(arg[0] == '1');
            break;
        default:
            break;
    }
}

/* -------------------------------------------------------------- worker */

/* What the radio is doing, cheapest test first: no link at all needs no
 * fork; a link with audio is checked now and then; a link without audio
 * (earbuds out of the case keep it for their buttons) is asked to play. */
static void bt_poll_link(void)
{
    static long next_check, next_nudge;
    static int nudges, misses, acl_last, quick;
    char mac[18], rx[18];
    long now = current_tick;
    int acl = bt_acl_count();

    /* a link came or went (no fork to see it): look a few times, quickly,
       for the PCM bluealsa brings up a moment later */
    if (acl != acl_last)
    {
        acl_last = acl;
        quick = 4;
        next_check = now + HZ;
    }
    if (acl == 0)
    {
        bt_set_link("");
        bt_set_rx("");
        nudges = 0;
        return;
    }
    if (bt_relink)
    {
        bt_relink = false;
        bt_set_link("");
        next_check = now;
    }
    if (bt_linked && bt_input_node < 0)
    {
        struct bt_device *d = bt_find(bt.dev, bt.count, bt.link);
        bt_input_node = bt_find_input_node(d ? d->name : "");
#ifndef SIMULATOR
        /* AVRCP is up only now: one that was deaf to it at first */
        if (bt_input_node >= 0)
            hiby_bt_mixer_full();
#endif
    }
    if (TIME_BEFORE(now, next_check))
        return;
    next_check = now + (quick ? (quick--, 2*HZ) : bt_linked || bt_rx_linked ? 15*HZ : 3*HZ);

    if (!bt_sink_mac(mac, rx))
        return;
    bt_set_rx(rx);
    /* a live link is only given up when it is missing twice running */
    if (!mac[0] && bt_linked && ++misses < 2)
    {
        next_check = now + 2*HZ;
        return;
    }
    misses = 0;
    bt_set_link(mac);
    if (!mac[0] && !rx[0] && bt.last[0] && nudges < 3 && TIME_AFTER(now, next_nudge))
    {
        nudges++;
        next_nudge = now + 10*HZ;
        hiby_debug_log("bt: link without audio, connecting %s", bt.last);
        bt_ctl("connect", bt.last, NULL);
        next_check = now;
    }
}

static void *bt_worker(void *arg)
{
    struct pollfd pfd;
    long next_refresh = 0, next_info = 0;
    FILE *scan = NULL;
    bool scan_rx = false;
    int rx_gen = 0;
    sigset_t sigpipe;
    (void)arg;

    /* Rockbox takes SIGPIPE for a crash: a bluetoothctl that went away
       makes a write here fail instead */
    sigemptyset(&sigpipe);
    sigaddset(&sigpipe, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &sigpipe, NULL);
    bt_load_last();
    bt_rx_on = access(BT_RX_FILE, F_OK) == 0;
    for (;;)
    {
        enum bt_job job;
        char mac[18], codec[BT_CODEC_LEN];
        int timeout;
        bool search;
        char c;

        pfd.fd = bt_wake[0];
        pfd.events = POLLIN;
        timeout = bt_power == BT_OFF ? -1 : bt.screen || bt_rx_linked ? 1000 : 3000;
        if (poll(&pfd, 1, timeout) > 0)
            while (read(bt_wake[0], &c, 1) == 1)
                ;

        pthread_mutex_lock(&bt_mtx);
        job = bt.job;
        bt.job = BT_JOB_NONE;
        snprintf(mac, sizeof(mac), "%s", bt.job_mac);
        snprintf(codec, sizeof(codec), "%s", bt.job_arg);
        pthread_mutex_unlock(&bt_mtx);
        if (job != BT_JOB_NONE)
        {
            /* the one radio pages a headset badly while it is also
               searching: a phone stops its search to pair, too */
            if (job == BT_JOB_CONNECT && scan && bt.scanning)
            {
                fputs("scan off\n", scan);
                fflush(scan);
                bt.scanning = false;
                /* once it is connected, only if asked again */
                if (bt.search == SEARCH_ASKED)
                    bt.search = SEARCH_IF_FREE;
            }
            bt_run_job(job, mac, codec);
            next_refresh = current_tick;
        }

        /* Receiving, the player is visible to a PC that wants to pair while
         * the screen is open, and the agent says yes to whatever it is
         * asked: no PIN, nothing to confirm. Only then, where the user is.
         * The same bluetoothctl searches, while the devices page is open. */
        search = bt.search == SEARCH_ASKED
                 || (bt.search == SEARCH_IF_FREE && !bt_linked && !bt_rx_linked);
        if (bt.screen && (bt_rx_on || search) && bt_power == BT_ON && !scan
            && (scan = bt_scan_open()))
        {
            scan_rx = bt_rx_on;
#ifndef SIMULATOR
            /* An iPhone lists only what says it is audio, and BlueZ stops
             * being visible after three minutes unless told otherwise. The
             * class goes in through btmgmt, which the kernel keeps; some
             * builds of it wait on a terminal, so it gets a second, and
             * hciconfig, which the next change of profile undoes, is the
             * fallback. 4/24: audio, headphones, which is what a PC then
             * draws it as; what it was paired as, a PC may remember. */
            if (scan_rx)
            {
                bt_ctl("discoverable-timeout", "0", NULL);
                bt_ctl("discoverable", "on", NULL);
                bt_cmd("hciconfig hci0 class 2>&1 | grep -q 'Class: 0x..0418' || { "
                       "btmgmt class 4 24 </dev/null >/dev/null 2>&1 & p=$!; "
                       "sleep 1; kill $p 2>/dev/null; "
                       "hciconfig hci0 class 2>&1 | grep -q 'Class: 0x..0418' || "
                       "hciconfig hci0 class 0x240418 2>&1; }; "
                       "hciconfig hci0 class 2>&1", NULL);
            }
#endif
            if (scan_rx)
                fputs("agent NoInputNoOutput\ndefault-agent\npairable on\n"
                      "discoverable on\n", scan);
            /* audio goes over classic Bluetooth: searching low energy too
               lists every beacon, watch and light bulb around */
            fputs("menu scan\ntransport bredr\nback\n", scan);
            fflush(scan);
            bt.scanning = false;
        }
        else if (scan && (fputs(scan_rx ? "yes\n" : "\n", scan) == EOF
                          || fflush(scan) == EOF))
        {
            /* its bluetoothctl went away: start another next time round */
            hiby_debug_log("bt: discovery stopped, restarting");
            bt_scan_close(scan);
            scan = NULL;
        }
        else if (scan && (!bt.screen || bt_power != BT_ON || scan_rx != bt_rx_on
                          || (!scan_rx && !search)))
        {
            fputs(scan_rx ? "discoverable off\nscan off\nexit\n" : "scan off\nexit\n",
                  scan);
            bt_scan_close(scan);
            scan = NULL;
        }
        if (bt.scanning != (scan && search))
        {
            bt.scanning = scan && search;
            if (scan)
            {
                fputs(bt.scanning ? "scan on\n" : "scan off\n", scan);
                fflush(scan);
            }
            bt.scan_since = next_refresh = current_tick;
            bt_changed();
        }
        if (bt_power != BT_ON)
            continue;
#ifndef SIMULATOR
        if (bt_rx_linked)
        {
            /* the duck as the tick sees it, when it changes */
            static int last_loud = -1, last_duck = -1;
            int loud = hiby_bt_rx_loud(HZ);
            if (loud != last_loud || bt_duck_now != last_duck)
                hiby_debug_log("bt: sender %s, music ducked %d%%",
                               loud ? "playing" : "quiet", bt_duck_now);
            last_loud = loud;
            last_duck = bt_duck_now;
        }
#endif
        bt_poll_link();
        if (bt_rx_linked)
        {
            pthread_mutex_lock(&bt_mtx);
            snprintf(mac, sizeof(mac), "%s", bt.rx);
            pthread_mutex_unlock(&bt_mtx);
            bt_rx_service(mac);
        }
        /* three commands a turn: often only while they can find something,
           and at once for a sender that has just come */
        if (bt.screen && (!TIME_BEFORE(current_tick, next_refresh)
                          || rx_gen != bt_rx_gen))
        {
            next_refresh = current_tick + (bt.scanning ? 2*HZ : 10*HZ);
            rx_gen = bt_rx_gen;
            bt_refresh_devices();
        }
        if (bt.screen && bt_linked && TIME_AFTER(current_tick, next_info))
        {
            next_info = current_tick + 30*HZ;
            bt_refresh_info(bt.link);
        }
    }
    return NULL;
}

static void bt_post(enum bt_job job, const char *mac, const char *arg)
{
    pthread_mutex_lock(&bt_mtx);
    bt.job = job;
    snprintf(bt.job_mac, sizeof(bt.job_mac), "%s", mac ? mac : "");
    snprintf(bt.job_arg, sizeof(bt.job_arg), "%s", arg ? arg : "");
    pthread_mutex_unlock(&bt_mtx);
    if (write(bt_wake[1], "", 1) < 0)
        hiby_debug_log("bt: wake failed");
}

static void bt_wake_worker(void)
{
    if (write(bt_wake[1], "", 1) < 0)
        hiby_debug_log("bt: wake failed");
}

/* --------------------------------------------------------- Rockbox side */

/* Lists sleep a second between redraws: wake them often enough to show
 * the rune's quarter-second blink, for as long as it blinks */
static int bt_blink_wake(struct timeout *tmo)
{
    (void)tmo;
    if (!bt_is_starting_fast())
        return 0;
    button_queue_post(BUTTON_NONE, 0);
    return HZ/8;
}

/* Bluetooth comes back the way it was left: rb_bt_on.txt is kept while it
 * is on (the bootloader then skips bt_suspend) */
void bt_boot_init(void)
{
    static struct timeout blink;
    pthread_t worker;

    if (pipe(bt_wake) < 0)
        return;
    fcntl(bt_wake[0], F_SETFL, O_NONBLOCK);
    fcntl(bt_wake[1], F_SETFL, O_NONBLOCK);
    if (pthread_create(&worker, NULL, bt_worker, NULL) != 0)
        return;
    pthread_detach(worker);
    bt_mix_apply();     /* Player Level holds from boot */
#ifndef SIMULATOR
    if (access(BT_BOOT_FILE, F_OK) != 0)
        return;
#endif
    bt_power = BT_STARTING;
    bt_post(BT_JOB_ON, NULL, NULL);
    timeout_register(&blink, bt_blink_wake, HZ/8, 0);
}

bool bt_is_enabled_fast(void)
{
    return bt_power == BT_ON;
}

bool bt_is_starting_fast(void)
{
    return bt_power == BT_STARTING;
}

bool bt_is_connected_fast(void)
{
    return bt_linked;
}

/* The jack playing beside the headset; the simulator pretends it is */
bool bt_is_dual_fast(void)
{
#ifdef SIMULATOR
    return bt_linked;
#else
    return hiby_pcm_mirror_active();
#endif
}

/* For %?Br: 0 Receive Audio off, 1 on and waiting, 2 a sender is on */
int bt_rx_state_fast(void)
{
    return bt_rx_linked ? 2 : bt_rx_on ? 1 : 0;
}

/* For %?Bs: 0 stopped (or no sender), 1 playing, 2 paused */
int bt_rx_status_fast(void)
{
    return bt_rx_linked ? bt.now.status : 0;
}

/* What is playing: the receiver while only a sender plays, both while both
 * do. With nothing playing the last one stays, so a pause does not swap
 * screens, and the keys stay with whoever was playing. */
static int bt_auto_view(void)
{
    static int last = BT_VIEW_PLAYER;
    int status = audio_status();
    bool local = (status & AUDIO_STATUS_PLAY) && !(status & AUDIO_STATUS_PAUSE);
    bool rx = bt_rx_linked && (bt.now.status == 1
#ifndef SIMULATOR
                               || hiby_bt_rx_loud(2*HZ)
#endif
                              );

    if (rx)
        last = local ? BT_VIEW_BOTH : BT_VIEW_RX;
    else if (local || !bt_rx_linked)
        last = BT_VIEW_PLAYER;
    return last;
}

/* Which WPS layout: Bluetooth View if set, else what is playing */
int bt_view_fast(void)
{
    int view = bt_auto_view();
    return global_settings.bt_view ? global_settings.bt_view - 1 : view;
}

/* The keys work the sender: it plays and the player does not, whatever
 * the screen shows */
bool bt_rx_keys_fast(void)
{
    return bt_rx_linked && bt_auto_view() == BT_VIEW_RX;
}

/* For the skin: the sender's 't'itle, 'a'rtist, a'l'bum, 'n'ame,
 * 'v'olume (%), 'e'lapsed and 'd'uration. NULL when there is none. */
const char *bt_rx_info(int what, char *buf, size_t len)
{
    struct bt_now np;
    unsigned long ms;

    if (!bt_rx_linked)
        return NULL;
    pthread_mutex_lock(&bt_mtx);
    np = bt.now;
    snprintf(buf, len, "%s", bt.rx_name[0] ? bt.rx_name : bt.rx);
    pthread_mutex_unlock(&bt_mtx);
    switch (what)
    {
        case 'n':
            break;
        case 't':
            snprintf(buf, len, "%s", np.title);
            break;
        case 'a':
            snprintf(buf, len, "%s", np.artist);
            break;
        case 'l':
            snprintf(buf, len, "%s", np.album);
            break;
        case 'v':
            if (np.vol < 0)
                return NULL;
            snprintf(buf, len, "%d", (np.vol * 100 + 63) / 127);
            break;
        case 'e':
            ms = np.pos;
            if (np.status == 1)
                ms += (current_tick - np.at) * (1000 / HZ);
            if (np.dur && ms > np.dur)
                ms = np.dur;
            format_time(buf, len, ms);
            break;
        case 'd':
            if (!np.dur)
                return NULL;
            format_time(buf, len, np.dur);
            break;
        default:
            return NULL;
    }
    return buf[0] ? buf : NULL;
}

/* The sender's transport, from the keys. Shown at once rather than when
 * the sender confirms it, so a second tap undoes the first. */
void bt_rx_play_pause(void)
{
    pthread_mutex_lock(&bt_mtx);
    if (bt.now.status == 1)
        bt.now.pos += (current_tick - bt.now.at) * (1000 / HZ);
    bt.now.at = current_tick;
    bt.now.status = bt.now.status == 1 ? 2 : 1;
    snprintf(bt.rx_cmd, sizeof(bt.rx_cmd), bt.now.status == 1 ? "Play" : "Pause");
    pthread_mutex_unlock(&bt_mtx);
    bt_wake_worker();
}

void bt_rx_skip(int dir)
{
    pthread_mutex_lock(&bt_mtx);
    snprintf(bt.rx_cmd, sizeof(bt.rx_cmd), dir > 0 ? "Next" : "Previous");
    pthread_mutex_unlock(&bt_mtx);
    bt_wake_worker();
}

/* The player's own audio at Player Level, and lower by the duck while the
 * sender plays; the sender's at its own volume. Tick-safe: factors only. */
static void bt_mix_apply(void)
{
    beep_duck_hold(100 - global_settings.bt_player_level * (100 - bt_duck_now) / 100);
#ifndef SIMULATOR
    hiby_bt_rx_volume(global_settings.bt_rx_volume);
#endif
}

void bt_mix_changed(int value)
{
    (void)value;
    bt_mix_apply();
}

#ifndef SIMULATOR
static int bt_tried_gen = -1;       /* link_gen last routed or tried */
static int bt_routed_gen = -1;      /* link_gen the PCM is on the headset for */
static int bt_input_attached = -1;
static bool bt_resume_on_route;
static int bt_rx_synced_gen;        /* rx_gen the receive pump is on */

/* From the button tick: what bt_sync() has to catch up with */
int bt_pending_event(void)
{
    bool routed = hiby_pcm_get_bt_mac() != NULL;

    if (routed && (!bt_linked || bt_link_gen != bt_routed_gen
                   || hiby_pcm_bt_lost()))
        return SYS_BT_UNPLUGGED;
    if ((bt_linked && bt_link_gen != bt_tried_gen)
        || (routed && bt_input_node != bt_input_attached)
        || bt_rx_gen != bt_rx_synced_gen
        || hiby_bt_rx_stalled())
        return SYS_BT_PLUGGED;
    return 0;
}

/* The jack's offset is the headset's own latency, which bluealsa does not
 * see: it differs from one headset (and codec) to the next, so each keeps
 * its own. A headset never set inherits whatever is set now. */
static void bt_offset_load(const char *mac)
{
    char line[40], m[18];
    int ms;
    FILE *fp = fopen(BT_OFFSET_FILE, "r");

    while (fp && fgets(line, sizeof(line), fp))
        if (sscanf(line, "%17s %d", m, &ms) == 2 && !strcmp(m, mac))
            global_settings.bt_wired_offset = ms;
    if (fp)
        fclose(fp);
}

static void bt_offset_save(const char *mac, int ms)
{
    char lines[BT_MAX_DEVICES][40], line[40], m[18];
    int n = 0, i;
    FILE *fp = fopen(BT_OFFSET_FILE, "r");

    while (fp && n < BT_MAX_DEVICES - 1 && fgets(line, sizeof(line), fp))
        if (sscanf(line, "%17s", m) == 1 && strcmp(m, mac))
            strcpy(lines[n++], line);
    if (fp)
        fclose(fp);
    snprintf(lines[n++], sizeof(lines[0]), "%s %d\n", mac, ms);
    fp = fopen(BT_OFFSET_FILE, "w");
    for (i = 0; fp && i < n; i++)
        fputs(lines[i], fp);
    if (fp)
        fclose(fp);
}

static void bt_route(const char *mac)
{
    static char dev[2][64];
    static int next;
    char *route = dev[next ^= 1];
    int status = audio_status();
    bool playing = (status & AUDIO_STATUS_PLAY) && !(status & AUDIO_STATUS_PAUSE);

    snprintf(route, sizeof(dev[0]), "bluealsa:DEV=%s,PROFILE=a2dp", mac);
    /* set first: a headset the PCM cannot open clears it again, and the
       jack plays instead */
    bt_routed_gen = bt_tried_gen;
    hiby_pcm_set_bt_mac(mac);
    if (pcm_alsa_switch_playback_device(route) != 0 || !hiby_pcm_get_bt_mac())
    {
        hiby_debug_log("bt: no route to %s", mac);
        hiby_pcm_set_bt_mac(NULL);
        pcm_alsa_switch_playback_device(BT_LOCAL_PLAYBACK_DEVICE);
        return;
    }
    bt_input_attached = -2;
    bt_offset_load(mac);
    /* the headset and the jack both */
    sound_set_volume(global_status.volume);
    if (playing)
    {
        audio_pause();
        sleep(HZ/4);
        audio_resume();
    }
    else if (bt_resume_on_route && (status & AUDIO_STATUS_PAUSE))
        audio_resume();
    bt_resume_on_route = false;
    hiby_debug_log("bt: routed to %s", mac);
}

/* The music steps aside while the sender plays, and comes back over half
 * a second once it has been quiet for one */
static int bt_rx_duck(struct timeout *tmo)
{
    static int depth;
    int full = global_settings.bt_rx_duck;

    (void)tmo;
    if (hiby_bt_rx_loud(HZ))
        depth = full;
    else
        depth = MAX(depth - MAX(full / 5, 1), 0);
    bt_duck_now = depth;
    bt_mix_apply();
    return depth || bt_rx_linked ? HZ/10 : 0;
}

void bt_sync(void)
{
    char link[18];

    if (bt_linked && bt_link_gen != bt_tried_gen)
    {
        bt_tried_gen = bt_link_gen;
        pthread_mutex_lock(&bt_mtx);
        snprintf(link, sizeof(link), "%s", bt.link);
        pthread_mutex_unlock(&bt_mtx);
        if (link[0])
            bt_route(link);
    }
    if (hiby_pcm_get_bt_mac() && bt_input_node != bt_input_attached)
    {
        int node = bt_input_node;
        if (node >= 0)
            button_add_input_node(BT_REMOTE_INPUT_IDX, node);
        else
            button_remove_input_device(BT_REMOTE_INPUT_IDX);
        bt_input_attached = node;
    }
    if (bt_rx_gen != bt_rx_synced_gen || hiby_bt_rx_stalled())
    {
        static struct timeout duck;
        char rx[18];
        bool changed = bt_rx_gen != bt_rx_synced_gen;

        if (changed)
            hiby_bt_rx_stop();
        bt_rx_synced_gen = bt_rx_gen;
        pthread_mutex_lock(&bt_mtx);
        snprintf(rx, sizeof(rx), "%s", bt.rx);
        snprintf(link, sizeof(link), "%s", bt.link);
        pthread_mutex_unlock(&bt_mtx);
        /* a sender came or went: the headset's buffer to match, by opening
           it again */
        if (changed)
        {
            hiby_pcm_set_low_latency(rx[0] != '\0');
            if (hiby_pcm_get_bt_mac() && link[0])
                bt_route(link);
        }
        if (rx[0])
        {
            hiby_bt_rx_start(rx);
            timeout_register(&duck, bt_rx_duck, HZ/10, 0);
        }
    }
}

/* Off the headset and paused, as a phone does when headphones go. The
 * switch is only safe with the stream stopped; a fade would leave it
 * running until the fade ends, and nobody is listening to it anyway. */
void bt_unroute(bool resume_later)
{
    int status = audio_status();
    bool fade = global_settings.fade_on_stop;
    bool lost = hiby_pcm_bt_lost();

    if (!hiby_pcm_get_bt_mac())
        return;
    hiby_debug_log("bt: unrouting%s", lost ? ", its audio went" : "");
    global_settings.fade_on_stop = false;
    audio_pause();
    global_settings.fade_on_stop = fade;
    pcm_play_stop();
    button_remove_input_device(BT_REMOTE_INPUT_IDX);
    bt_input_attached = -1;
    hiby_pcm_set_bt_mac(NULL);
    pcm_alsa_switch_playback_device(BT_LOCAL_PLAYBACK_DEVICE);
    bt_resume_on_route = (resume_later || lost) && (status & AUDIO_STATUS_PLAY)
                         && !(status & AUDIO_STATUS_PAUSE);
    /* the link is still up and the headset will be back on it: the worker
       sees it go and come again, and that routes it afresh */
    if (lost)
    {
        bt_relink = true;
        bt_wake_worker();
    }
}
#else
void bt_unroute(bool resume_later)
{
    (void)resume_later;
}
#endif

void bt_toggle_power(void)
{
    if (bt_power == BT_OFF)
    {
        bt_power = BT_STARTING;
        bt_post(BT_JOB_ON, NULL, NULL);
    }
    else
    {
        bt_unroute(false);
        bt_power = BT_OFF;
        bt_post(BT_JOB_OFF, NULL, NULL);
    }
    bt_changed();
}

static const char *bt_power_str(void)
{
    return S(bt_power == BT_ON ? LANG_ON :
             bt_power == BT_STARTING ? LANG_BT_TURNING_ON : LANG_OFF);
}

const char *bt_qs_val(char *buf, size_t len)
{
    snprintf(buf, len, "%s", bt_power_str());
    return buf;
}

/* --------------------------------------------------------------- screens */

/* A copy of the shared state, taken when it changes */
static struct
{
    struct bt_device dev[BT_MAX_DEVICES];
    int count;
    char link[18], rx[18], busy[18], codec[BT_CODEC_LEN];
    char codecs[BT_MAX_CODECS][BT_CODEC_LEN];
    int ncodecs, rate;
    bool scanning, pairing;
    long scan_since;
    int gen;
} snap;

static void bt_snapshot(void)
{
    int msg;
    char passkey[8];

    snap.gen = bt_gen;
    pthread_mutex_lock(&bt_mtx);
    memcpy(snap.dev, bt.dev, sizeof(snap.dev));
    snap.count = bt.count;
    strcpy(snap.link, bt.link);
    strcpy(snap.rx, bt.rx);
    strcpy(snap.busy, bt.busy);
    strcpy(snap.codec, bt.codec);
    memcpy(snap.codecs, bt.codecs, sizeof(snap.codecs));
    snap.ncodecs = bt.ncodecs;
    snap.rate = bt.rate;
    snap.scanning = bt.scanning;
    snap.pairing = bt.pairing;
    snap.scan_since = bt.scan_since;
    msg = bt.msg;
    bt.msg = 0;
    strcpy(passkey, bt.passkey);
    pthread_mutex_unlock(&bt_mtx);

    if (msg)
        splash(HZ*2, ID2P(msg));
    /* a device that shows a code: the user says whether it matches */
    if (passkey[0] && bt.answer < 0)
    {
        const char *lines[] = { S(LANG_BT_PAIR_CONFIRM), passkey };
        const struct text_message message = { lines, 2 };
        bt.answer = gui_syncyesno_run(&message, NULL, NULL) == YESNO_YES;
    }
}

static const char *bt_device_state(const struct bt_device *d, char *buf, size_t len)
{
    /* the state first: after a long name it scrolled out of sight */
    if (!strcmp(d->mac, snap.busy))
        snprintf(buf, len, "%s %s", S(snap.pairing ? LANG_BT_PAIRING :
                                      LANG_BT_CONNECTING), d->name);
    else if (!strcmp(d->mac, snap.link) && d->battery >= 0)
        snprintf(buf, len, "%s %d%%: %s", S(LANG_BT_CONNECTED), d->battery, d->name);
    else if (!strcmp(d->mac, snap.link))
        snprintf(buf, len, "%s: %s", S(LANG_BT_CONNECTED), d->name);
    else if (!strcmp(d->mac, snap.rx))
        snprintf(buf, len, "%s: %s", S(LANG_BT_RECEIVING), d->name);
    else
        snprintf(buf, len, "%s", d->name);
    return buf;
}

/* The Bluetooth screen: the switches and levels, and the devices, paired
 * and around, a page of their own */
enum { ROW_POWER, ROW_RECEIVE, ROW_DEVICES, ROW_PAIRED, ROW_OTHER, ROW_DEVICE,
       ROW_SEARCH, ROW_FORGET_ALL, ROW_OFFSET, ROW_CALIBRATE, ROW_DUAL_WIRED,
       ROW_RX_DUCK };
static struct { unsigned char kind, dev; } rows[BT_MAX_DEVICES + 8];
static int nrows;
static bool bt_found_other;
static bool bt_devices;     /* the devices page is open */

static void bt_build_rows(void)
{
    bool other = false;
    int i;

    nrows = 0;
    if (!bt_devices)
    {
        rows[nrows++].kind = ROW_POWER;
        if (bt_power == BT_ON)
        {
            rows[nrows++].kind = ROW_RECEIVE;
            rows[nrows++].kind = ROW_DEVICES;
        }
        rows[nrows++].kind = ROW_OFFSET;
        rows[nrows++].kind = ROW_CALIBRATE;
        rows[nrows++].kind = ROW_DUAL_WIRED;
        if (bt_rx_on)
            rows[nrows++].kind = ROW_RX_DUCK;
    }
    else if (bt_power == BT_ON)
    {
        for (i = 0; i < snap.count; i++)
        {
            if (i == 0 && snap.dev[i].paired)
                rows[nrows++].kind = ROW_PAIRED;
            if (!snap.dev[i].paired && !other)
            {
                rows[nrows++].kind = ROW_OTHER;
                other = true;
            }
            rows[nrows].kind = ROW_DEVICE;
            rows[nrows++].dev = i;
        }
        if (!other)
            rows[nrows++].kind = ROW_OTHER;
        /* searching, found nothing yet, or stopped: always said */
        rows[nrows++].kind = ROW_SEARCH;
        bt_found_other = other;
        if (snap.count && snap.dev[0].paired)
            rows[nrows++].kind = ROW_FORGET_ALL;
    }
}

static const char *bt_row_name(int i, void *data, char *buf, size_t len)
{
    (void)data;
    if (i < 0 || i >= nrows)
        return "";
    switch (rows[i].kind)
    {
        case ROW_POWER:
            snprintf(buf, len, "%s: %s", S(LANG_BT_BLUETOOTH), bt_power_str());
            return buf;
        case ROW_RECEIVE:
            snprintf(buf, len, "%s: %s", S(LANG_BT_RECEIVE),
                     S(bt_rx_switching == RX_TURNING_ON ? LANG_BT_TURNING_ON :
                       bt_rx_switching == RX_TURNING_OFF ? LANG_BT_TURNING_OFF :
                       bt_rx_on ? LANG_ON : LANG_OFF));
            return buf;
        case ROW_DEVICES:
        {
            /* what is connected, so the page need not be opened to see */
            const struct bt_device *d = bt_find(snap.dev, snap.count, snap.link);
            const struct bt_device *r = bt_find(snap.dev, snap.count, snap.rx);
            snprintf(buf, len, "%s%s%s%s%s", S(LANG_BT_DEVICES),
                     d || r ? ": " : "", d ? d->name : "",
                     d && r ? ", " : "", r ? r->name : "");
            return buf;
        }
        case ROW_PAIRED:
            return S(LANG_BT_PAIRED_DEVICES);
        case ROW_OTHER:
            return S(LANG_BT_OTHER_DEVICES);
        case ROW_SEARCH:
        {
            long secs = (current_tick - snap.scan_since) / HZ;
            if (!snap.scanning)
                return S(LANG_BT_SEARCH_STOPPED);
            snprintf(buf, len, "%s (%lds)", S(!bt_found_other && secs >= 20
                     ? LANG_BT_NOTHING_FOUND : LANG_BT_SEARCHING), secs);
            return buf;
        }
        case ROW_DEVICE:
            return bt_device_state(&snap.dev[rows[i].dev], buf, len);
        case ROW_FORGET_ALL:
            return S(LANG_BT_FORGET_ALL);
        case ROW_OFFSET:
            snprintf(buf, len, "%s: %d ms", S(LANG_BT_WIRED_OFFSET),
                     global_settings.bt_wired_offset);
            return buf;
        case ROW_CALIBRATE:
            return S(LANG_BT_CALIBRATE);
        case ROW_DUAL_WIRED:
            snprintf(buf, len, "%s: %d%%", S(LANG_BT_DUAL_WIRED),
                     global_settings.bt_dual_wired);
            return buf;
        case ROW_RX_DUCK:
            snprintf(buf, len, "%s: %d%%", S(LANG_BT_RX_DUCK),
                     global_settings.bt_rx_duck);
            return buf;
    }
    return "";
}

static enum themable_icons bt_row_icon(int i, void *data)
{
    (void)data;
    if (i < 0 || i >= nrows)
        return Icon_NOICON;
    switch (rows[i].kind)
    {
        /* devices apart from the screen's own lines: the one playing
           gets a note, the rest a device */
        case ROW_DEVICE:
            return strcmp(snap.dev[rows[i].dev].mac, snap.link)
                   && strcmp(snap.dev[rows[i].dev].mac, snap.rx)
                   ? Icon_System_menu : Icon_Audio;
        case ROW_DEVICES:
            return Icon_Submenu;
        case ROW_POWER:
        case ROW_RECEIVE:
        case ROW_OFFSET:
        case ROW_DUAL_WIRED:
        case ROW_RX_DUCK:
            return Icon_Menu_setting;
        case ROW_CALIBRATE:
        case ROW_FORGET_ALL:
            return Icon_Menu_functioncall;
    }
    return Icon_NOICON;
}

static bool bt_context;

/* A long press is "open it"; the worker's news redraws the rows */
static int bt_screen_cb(int action, struct gui_synclist *lists)
{
    static long last_sec;

    if (action == ACTION_STD_CONTEXT)
    {
        bt_context = true;
        return ACTION_STD_OK;
    }
    /* switched off: no devices to show */
    if (bt_devices && bt_power != BT_ON)
        return ACTION_STD_CANCEL;
    if (snap.gen != bt_gen)
    {
        bt_snapshot();
        bt_build_rows();
        gui_synclist_set_nb_items(lists, nrows);
        return ACTION_REDRAW;
    }
    if (snap.scanning && current_tick / HZ != last_sec)
    {
        last_sec = current_tick / HZ;
        return ACTION_REDRAW;
    }
    return action;
}

static bool bt_page_stale;

/* The page's lines are fixed text: on news, leave and build them again */
static int bt_page_cb(int action, struct gui_synclist *lists)
{
    (void)lists;
    if (action != ACTION_STD_OK && snap.gen != bt_gen)
    {
        bt_page_stale = true;
        return ACTION_STD_CANCEL;
    }
    return action;
}

static void bt_codec_picker(void)
{
    struct simplelist_info info;
    char mac[18];
    int i;

    if (!snap.ncodecs)
    {
        splash(HZ, ID2P(LANG_BT_NO_CODECS));
        return;
    }
    simplelist_info_init(&info, (char *)S(LANG_BT_SELECT_CODEC), 0, NULL);
    simplelist_reset_lines();
    for (i = 0; i < snap.ncodecs; i++)
    {
        simplelist_addline("%s", snap.codecs[i]);
        if (!strcmp(snap.codecs[i], snap.codec))
            info.selection = i;
    }
    info.count = simplelist_get_line_count();
    simplelist_show_list(&info);
    if (info.selection < 0 || info.selection >= snap.ncodecs
        || !strcmp(snap.codecs[info.selection], snap.codec))
        return;
    /* bluealsa takes no new codec while its PCM is open */
    strcpy(mac, snap.link);
    bt_unroute(true);
    bt_post(BT_JOB_CODEC, mac, snap.codecs[info.selection]);
}

enum { DET_STATUS, DET_CODEC, DET_RATE, DET_BATTERY, DET_CONNECT, DET_FORGET };

/* A device's own page: what it is doing, and what can be done to it */
static void bt_device_page(const char *mac)
{
    struct simplelist_info info;
    unsigned char kind[8];
    char title[BT_NAME_LEN];
    int sel = 0;

    while (1)
    {
        const struct bt_device *d = bt_find(snap.dev, snap.count, mac);
        bool headset = !strcmp(snap.link, mac), busy = !strcmp(snap.busy, mac);
        bool linked = headset || !strcmp(snap.rx, mac);
        int n = 0;

        if (!d)
            return;     /* forgotten */
        strcpy(title, d->name);
        simplelist_info_init(&info, title, 0, NULL);
        simplelist_reset_lines();
        simplelist_addline("%s: %s", S(LANG_BT_STATUS),
                           S(busy && snap.pairing ? LANG_BT_PAIRING :
                             busy ? LANG_BT_CONNECTING :
                             linked ? LANG_BT_CONNECTED : LANG_BT_DISCONNECTED));
        kind[n++] = DET_STATUS;
        if (headset)
        {
            simplelist_addline("%s: %s", S(LANG_BT_CODEC),
                               snap.codec[0] ? snap.codec : S(LANG_UNKNOWN));
            kind[n++] = DET_CODEC;
            if (snap.rate)
            {
                simplelist_addline("%s: %d Hz", S(LANG_BT_SAMPLE_RATE), snap.rate);
                kind[n++] = DET_RATE;
            }
        }
        if (d->battery >= 0)
        {
            simplelist_addline("%s: %d%%", S(LANG_BATTERY_MENU), d->battery);
            kind[n++] = DET_BATTERY;
        }
        if (!busy)
        {
            simplelist_addline("%s", S(linked ? LANG_BT_DISCONNECT : LANG_BT_CONNECT));
            kind[n++] = DET_CONNECT;
        }
        if (d->paired)
        {
            simplelist_addline("%s", S(LANG_BT_FORGET));
            kind[n++] = DET_FORGET;
        }
        info.count = n;
        info.selection = sel < n ? sel : n - 1;
        info.action_callback = bt_page_cb;
        bt_page_stale = false;
        simplelist_show_list(&info);
        if (bt_page_stale)
        {
            bt_snapshot();
            continue;
        }
        if (info.selection < 0)
            return;
        sel = info.selection;
        switch (kind[sel])
        {
            case DET_CODEC:
                bt_codec_picker();
                break;
            case DET_CONNECT:
                /* a sender going leaves the headset alone */
                if (headset || !linked)
                    bt_unroute(!linked);
                bt_post(linked ? BT_JOB_DISCONNECT : BT_JOB_CONNECT, mac, NULL);
                break;
            case DET_FORGET:
                if (confirm_delete_yesno(title, NULL) == YESNO_YES)
                {
                    if (linked)
                        bt_unroute(false);
                    bt_post(BT_JOB_FORGET, mac, NULL);
                    return;
                }
                break;
        }
        bt_snapshot();
    }
}

/* Dual output is set by ear: a metronome on both, 120 a minute in fours,
 * and the jack moved until the two clicks are one. Beat one stands out: with
 * all beats alike, half a second off would sound right too. */
static struct
{
    long rate, pos;     /* pos: frames into the beat */
    int beat;
    int16_t buf[256*2];
} click;

static void click_more(const void **start, size_t *size)
{
    long len = click.rate / 25;     /* 40 ms, dying away */

    for (unsigned i = 0; i < ARRAYLEN(click.buf); i += 2)
    {
        int v = 0;
        if (click.pos < len)
        {
            long cosine, left = (len - click.pos) * 1024 / len;
            uint32_t phase = (uint64_t)click.pos * (click.beat ? 1000 : 2000)
                             * 0xffffffffu / click.rate;
            v = (fp_sincos(phase, &cosine) >> 16) * left / 1024 * left / 1024
                / (click.beat ? 4 : 2);
        }
        click.buf[i] = click.buf[i + 1] = v;
        if (++click.pos >= click.rate / 2)
        {
            click.pos = 0;
            click.beat = (click.beat + 1) % 4;
        }
    }
    *start = click.buf;
    *size = sizeof(click.buf);
}

/* On every change, too: a headset that went and came back stops the PCM */
static void click_play(int value)
{
    (void)value;
    if (pcm_is_playing()
        && mixer_channel_status(PCM_MIXER_CHAN_SYNC) == CHANNEL_PLAYING)
        return;
    click.rate = mixer_get_frequency();
    click.pos = click.beat = 0;
    mixer_channel_set_amplitude(PCM_MIXER_CHAN_SYNC, MIX_AMP_UNITY);
    mixer_channel_play_data(PCM_MIXER_CHAN_SYNC, click_more, NULL, 0);
}

static int calibrate_from;

/* Which way it went, as + and - alone do not say */
static const char *calibrate_str(char *buf, size_t len, int value, const char *unit)
{
    if (value == calibrate_from)
        snprintf(buf, len, "%d %s", value, unit);
    else
        snprintf(buf, len, "%d %s: %s", value, unit,
                 S(value > calibrate_from ? LANG_BT_WIRED_LATER : LANG_BT_WIRED_EARLIER));
    return buf;
}

/* + holds the jack back more, - less, when it plays beside a headset */
static void bt_offset_set(const char *title,
                          const char *(*formatter)(char *, size_t, int, const char *),
                          void (*changed)(int))
{
    set_int(title, "ms", UNIT_MS, &global_settings.bt_wired_offset, changed,
            5, -500, 1000, formatter);
    settings_save();
#ifndef SIMULATOR
    if (snap.link[0])   /* this headset's, from now on */
        bt_offset_save(snap.link, global_settings.bt_wired_offset);
#endif
}

static void bt_calibrate(void)
{
    int status = audio_status();
    bool playing = (status & AUDIO_STATUS_PLAY) && !(status & AUDIO_STATUS_PAUSE);

    if (!bt_linked || !headphones_inserted())
    {
        splash(HZ*2, ID2P(LANG_BT_CALIBRATE_NEEDS));
        return;
    }
    if (playing)
        audio_pause();
    calibrate_from = global_settings.bt_wired_offset;
    click_play(0);
    bt_offset_set(S(LANG_BT_CALIBRATE), calibrate_str, click_play);
    mixer_channel_stop(PCM_MIXER_CHAN_SYNC);
    if (playing)
        audio_resume();
}

/* The main page, or with devices set the devices page */
static void bt_list(bool devices)
{
    struct simplelist_info info;
    int sel = 0;

    if (devices)
    {
        bt.search = SEARCH_IF_FREE;
        bt_wake_worker();
    }
    while (1)
    {
        bt_devices = devices;
        bt_build_rows();
        simplelist_info_init(&info, (char *)S(devices ? LANG_BT_DEVICES :
                                              LANG_BT_BLUETOOTH), nrows, NULL);
        info.get_name = bt_row_name;
        info.get_icon = bt_row_icon;
        info.action_callback = bt_screen_cb;
        info.selection = sel < nrows ? sel : nrows - 1;
        info.title_icon = Icon_Submenu;
        bt_context = false;
        simplelist_show_list(&info);
        if (info.selection < 0)
            break;
        sel = info.selection;

        switch (rows[sel].kind)
        {
            case ROW_POWER:
                bt_toggle_power();
                break;
            case ROW_DEVICES:
                bt_list(true);
                break;
            case ROW_DUAL_WIRED:
                set_int(S(LANG_BT_DUAL_WIRED), "%", UNIT_PERCENT,
                        &global_settings.bt_dual_wired, NULL, 5, 0, 100, NULL);
                settings_save();
                break;
            case ROW_RECEIVE:
                if (bt_rx_switching != RX_SETTLED)
                    break;
                /* bluealsa restarts: the headset's PCM goes with it */
                bt_unroute(true);
                bt_rx_switching = bt_rx_on ? RX_TURNING_OFF : RX_TURNING_ON;
                bt_post(BT_JOB_RECEIVE, NULL, bt_rx_on ? "0" : "1");
                break;
            case ROW_DEVICE:
            {
                char mac[18];
                strcpy(mac, snap.dev[rows[sel].dev].mac);
                /* a tap connects; a connected one, or a long press, opens */
                if (bt_context || !strcmp(mac, snap.link) || !strcmp(mac, snap.rx))
                    bt_device_page(mac);
                else if (strcmp(mac, snap.busy))
                {
                    bt_unroute(true);
                    bt_post(BT_JOB_CONNECT, mac, NULL);
                }
                break;
            }
            case ROW_SEARCH:
                bt.search = SEARCH_ASKED;
                bt_wake_worker();
                break;
            case ROW_FORGET_ALL:
            {
                const char *lines[] = { S(LANG_BT_FORGET_ALL) };
                const struct text_message message = { lines, 1 };
                if (gui_syncyesno_run(&message, NULL, NULL) == YESNO_YES)
                {
                    bt_unroute(false);
                    bt_post(BT_JOB_FORGET_ALL, NULL, NULL);
                }
                break;
            }
            case ROW_OFFSET:
                bt_offset_set(S(LANG_BT_WIRED_OFFSET), NULL, NULL);
                break;
            case ROW_CALIBRATE:
                bt_calibrate();
                break;
            case ROW_RX_DUCK:
                set_int(S(LANG_BT_RX_DUCK), "%", UNIT_PERCENT,
                        &global_settings.bt_rx_duck, NULL, 5, 0, 100, NULL);
                settings_save();
                break;
        }
        bt_snapshot();
    }
    if (devices)
    {
        bt.search = SEARCH_NO;
        bt_wake_worker();
    }
}

int hiby_bluetooth_menu(void)
{
    bt.screen = true;
    bt_wake_worker();
    bt_snapshot();
    bt_list(false);
    bt.screen = false;
    bt_wake_worker();
    return 0;
}

#endif /* HAVE_HIBY_BLUETOOTH */
