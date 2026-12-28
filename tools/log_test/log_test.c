/* The debug log, the crash log and the report, on a made-up card in ./card.
 * Each session is a child process, since that is what ends. */

#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "crashlog-linux.h"
#include "debuglog-linux.h"
#include "../../apps/hiby_report.c"

#undef popen
#undef pclose
#undef system

const char rbversion[] = "v0.0.0-test";

FILE *hiby_popen(const char *cmd, const char *mode) { return popen(cmd, mode); }
int hiby_pclose(FILE *fp) { return pclose(fp); }
int hiby_system(const char *cmd) { return system(cmd); }

#define LOG "card/rockbox-bt-debug.log"
#define OLD "card/rockbox-bt-debug.old.log"

static int checks, failures;

static void check(bool ok, const char *what)
{
    checks++;
    if (!ok)
    {
        failures++;
        printf("FAIL: %s\n", what);
    }
}

static char *slurp(const char *path)
{
    static char buf[1 << 20];
    FILE *fp = fopen(path, "r");
    size_t n = fp ? fread(buf, 1, sizeof(buf) - 1, fp) : 0;
    buf[n] = '\0';
    if (fp)
        fclose(fp);
    return buf;
}

static void spit(const char *path, const char *text)
{
    FILE *fp = fopen(path, "w");
    fputs(text, fp);
    fclose(fp);
}

static void fresh_card(void)
{
    check(system("rm -rf card && mkdir -p card/.rockbox") == 0, "card made");
    spit("card/boot_id", "11111111-2222-3333-4444-555555555555\n");
}

static void on_crash(int sig, siginfo_t *info, void *context)
{
    (void)context;
    crashlog_write(sig, 0x1234, info->si_addr);
    _exit(3);
}

enum { END_CLEAN, END_KILLED, END_CRASH, END_PANIC };

static void session(int how)
{
    pid_t pid = fork();
    if (pid == 0)
    {
        struct sigaction sa = { .sa_sigaction = on_crash, .sa_flags = SA_SIGINFO };
        sigaction(SIGSEGV, &sa, NULL);
        crashlog_init("card/.rockbox/crash.log");
        debuglog_init("card");
        hiby_debug_log("screen: %s", "wps");
        for (int i = 0; i < 5; i++)
            debuglog_action(3, 57);
        debuglog_action(3, 58);
        if (how == END_CLEAN)
            debuglog_end("power off");
        else if (how == END_CRASH)
            raise(SIGSEGV);
        else if (how == END_PANIC)
        {
            crashlog_panic("out of things");
            debuglog_end("restart");    /* panicf() reboots through here */
        }
        else
            raise(SIGKILL);
        _exit(0);
    }
    waitpid(pid, NULL, 0);
}

static void test_sessions(void)
{
    char *s;

    fresh_card();
    session(END_CLEAN);
    session(END_KILLED);
    s = slurp(LOG);
    check(strstr(s, "start: v0.0.0-test, last session: clean\n") != NULL, "first start");
    check(strstr(s, "end: power off") != NULL, "a clean end is logged");
    check(strstr(s, "action") == NULL, "actions stay off the card");
    check(strstr(strstr(s, "end:"), "last session: clean\n") != NULL, "clean noticed");
    session(END_CRASH);
    s = slurp(LOG);
    check(strstr(s, "last session: killed") != NULL, "a kill is noticed");
    check(strstr(s, "action 3/57\n") != NULL, "the trail of what was killed");
    check(strstr(s, "action 3/57, 4 more\n") != NULL, "repeats are counted");
    check(strstr(s, "action 3/58\n") != NULL, "up to its last action");
    session(END_PANIC);
    check(strstr(slurp(LOG), "last session: crashed") != NULL, "a crash is noticed");
    s = slurp("card/.rockbox/crash.log");
    check(strstr(s, "=== crash: signal 11") != NULL, "crash.log entry");
    check(strstr(s, "version v0.0.0-test, time ") != NULL, "with its version");
    check(strstr(s, "action 3/58\n") != NULL, "and its trail");
    check(strstr(s, "backtrace:\n") > strstr(s, "action 3/58\n"), "and a backtrace");
    check(strstr(s, "=== panic: out of things") != NULL, "a panic too");
    session(END_KILLED);
    s = slurp(LOG);
    check(strstr(strstr(s, "last session: crashed") + 1, "last session: crashed") != NULL,
          "a panic is not a clean end, though it reboots");
    spit("card/boot_id", "99999999-2222-3333-4444-555555555555\n");
    session(END_CLEAN);
    check(strstr(slurp(LOG), "last session: the player was reset") != NULL, "a reset is noticed");
}

static void test_log(void)
{
    char big[300], trail[9000], *s;
    struct stat st;

    fresh_card();
    debuglog_init("card");
    debuglog_hold(true);
    hiby_debug_log("while a PC has the card");
    debuglog_hold(false);
    check(!strstr(slurp(LOG), "a PC has"), "nothing written while held");
    trail[debuglog_trail(trail, sizeof(trail) - 1)] = '\0';
    check(strstr(trail, "a PC has") != NULL, "but it is in the trail");

    hiby_debug_log("two\nlines\r\n");
    check(strstr(slurp(LOG), "two lines\n") != NULL, "one line each");

    s = strdup(slurp(LOG));
    hiby_debug_log("%s", "\n");
    check(!strcmp(s, slurp(LOG)), "an empty line is none");
    free(s);

    memset(big, 'x', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    for (int i = 0; i < 4000; i++)
        hiby_debug_log("%d %s%s", i, big, big);
    check(stat(LOG, &st) == 0 && st.st_size <= 512*1024 + 400, "the log is bounded");
    check(stat(OLD, &st) == 0 && st.st_size <= 512*1024 + 400, "and so is the old one");
    check(strstr(slurp(LOG), " 3999 x") != NULL, "the newest line is there");
    check(debuglog_trail(trail, sizeof(trail)) == 8192, "the trail is full");
    check(trail[8191] == '\n', "and ends in a whole line");
}

static void masked(const char *in, const char *want)
{
    char text[400];
    struct report r = { text, 0 };

    r.len = snprintf(text, sizeof(text), "%s", in);
    mask(&r, 0);
    checks++;
    if (strcmp(text, want))
    {
        failures++;
        printf("FAIL: mask\n  in   %s\n  got  %s\n  want %s\n", in, text, want);
    }
}

static void test_mask(void)
{
    fresh_card();
    spit("card/.rockbox/wifi.conf",
         "ctrl_interface=/var/run/wpa_supplicant\n"
         "network={\n\tssid=\"Home Sweet\"\n\tpsk=\"hunter2hunter2\"\n}\n"
         "network={\n\tssid=\"Cafe\"\n\tkey_mgmt=NONE\n}\n");
    masked("bt: link AC:DE:48:00:11:22", "bt: link xx:xx:xx:xx:11:22");
    masked("AC:DE:48:00:11:22", "xx:xx:xx:xx:11:22");
    masked("/org/bluez/hci0/dev_AC_DE_48_00_11_22/x", "/org/bluez/hci0/dev_xx_xx_xx_xx_11_22/x");
    masked("Device AC:DE:48:00:11:22 AC-DE-48-00-11-22", "Device xx:xx:xx:xx:11:22 *****************");
    masked("[ [0;92mNEW [0m] Device AC:DE:48:00:11:22 Anna's Buds ",
           "[ [0;92mNEW [0m] Device xx:xx:xx:xx:11:22 *********** ");
    masked("[CHG] Device AC:DE:48:00:11:22 Name: Anna's Buds", "[CHG] Device xx:xx:xx:xx:11:22 Name: ***********");
    masked("[CHG] Device AC:DE:48:00:11:22 Connected: yes", "[CHG] Device xx:xx:xx:xx:11:22 Connected: yes");
    masked("Device AC:DE:48:00:11:22 not available", "Device xx:xx:xx:xx:11:22 not available");
    masked("12-28 14:03:05 123.4    Name: Anna's Buds", "12-28 14:03:05 123.4    Name: ***********");
    masked("\tAlias: Anna's Buds\n\tPaired: yes", "\tAlias: ***********\n\tPaired: yes");
    masked("pair:  [0;94m[Anna's Buds] [0m# pair", "pair:  [0;94m[***********] [0m# pair");
    masked("[bluetooth]# connect", "[bluetooth]# connect");
    masked("input: Anna's Buds (AVRCP) as /devices/virtual/input/input5",
           "input: *********** (AVRCP) as /devices/virtual/input/input5");
    masked("input: gpio-keys as /devices/platform/input0", "input: gpio-keys as /devices/platform/input0");
    masked("play: /Music/Say My Name: Live.flac", "play: /Music/Say My Name: Live.flac");
    masked("/2026-12-28-14-03-05.jpg", "/2026-12-28-14-03-05.jpg");
    masked("UUIDs: 0000fe9f-0000-1000-8000-00805f9b34fb", "UUIDs: 0000fe9f-0000-1000-8000-00805f9b34fb");
    masked("wifi 9: a4:91:b1:00:aa:bb\t2412\t-40\t[WPA2-PSK-CCMP][ESS]\tThe Neighbours",
           "wifi 9: xx:xx:xx:xx:aa:bb\t2412\t-40\t[WPA2-PSK-CCMP][ESS]\t**************");
    masked("wifi 9: 0\tOld Flat\tany\t[CURRENT]", "wifi 9: 0\t********\tany\t[CURRENT]");
    masked("0\tOld Flat\ta4:91:b1:00:aa:bb\t", "0\t********\txx:xx:xx:xx:aa:bb\t");
    masked("bssid=a4:91:b1:00:aa:bb\nssid=Old Flat\nid=0",
           "bssid=xx:xx:xx:xx:aa:bb\nssid=********\nid=0");
    masked("wifi 30: state 1 -> 2 Old Flat", "wifi 30: state 1 -> 2 ********");
    masked("wifi 30: state 1 -> 2", "wifi 30: state 1 -> 2");
    masked("Connecting with channel (1) ssid \"Old Flat\", len (8)",
           "Connecting with channel (1) ssid \"********\", len (8)");
    masked("spawn failed (x): wpa_cli -i wlan0 set_network 1 psk '\"secret99\"' >/dev/null",
           "spawn failed (x): wpa_cli -i wlan0 set_network 1 psk************************");
    masked("joined Cafe, then Home Sweet with hunter2hunter2",
           "joined 1111, then 0000000000 with **************");
    masked("inet6 addr: 2001:db8::a691:b1ff:fe00:aabb/64 Scope:Global",
           "inet6 addr: ******************************** Scope:Global");
    masked("inet addr:192.168.1.20  Mask:255.255.255.0", "inet addr:192.168.1.20  Mask:255.255.255.0");
    masked("token ghu_11ABCdef here", "token ghu_******** here");
    masked("12-28 14:03:05 123.4 play: FLAC 44100 Hz", "12-28 14:03:05 123.4 play: FLAC 44100 Hz");
    masked("```\nnot out of its block", "'''\nnot out of its block");
    masked("Set-Cookie: _gh_sess=vv%2B; path=/", "Set-Cookie: **********************");
    masked("set-cookie: _octo=GH1.1", "set-cookie: ***********");
}

static void test_report(void)
{
    char path[64], *s;

    fresh_card();
    session(END_CRASH);
    debuglog_init("card");
    spit("card/.rockbox/wifi.conf", "network={\n\tssid=\"Home Sweet\"\n\tpsk=\"hunter2hunter2\"\n}\n");
    FILE *fp = fopen(LOG, "a");
    for (int i = 0; i < 3000; i++)
        fprintf(fp, "line %d on Home Sweet \"quoted\" back\\slash \x01 \xff \xe1\xbb\x9d @claude\r\n", i);
    fprintf(fp, "[NEW] Device AC:DE:48:00:11:22 Anna's Buds\n");
    fclose(fp);
    fp = fopen("card/.rockbox/crash.log", "a");
    fprintf(fp, "splash: Anna's Buds\n");
    fclose(fp);
    check(!hiby_report_signed_in(), "not signed in");
    check(!hiby_report_send(), "so nothing is sent");
    for (int i = 0; i < REPORT_SLOTS + 2; i++)
    {
        snprintf(path, sizeof(path), "crash %d, \"Home Sweet\" @home", i);
        check(hiby_report_save(path), "saved");
    }
    s = slurp(REPORT_DIR "/1.json");
    check(!strncmp(s, "{\"title\":\"v0.0.0-test: crash 2, \\\"0000000000\\\" (at)home\"", 40),
          "the oldest make room");
    check(!strstr(s, "Home Sweet") && !strstr(s, "hunter2"), "no names or passwords");
    check(!strstr(s, "Anna"), "nor a headset's, wherever it was before it was known");
    check(!strchr(s, '@'), "nobody is pinged");
    check(strstr(s, "crashed, see crash.log") != NULL, "says how the last session ended");
    check(strstr(s, "=== crash: signal 11") != NULL, "has the crash");
    check(strstr(s, "line 2999 ") != NULL, "has the end of the log");
    check(strstr(s, "(at)claude\\n") != NULL, "with nothing for a carriage return");
    snprintf(path, sizeof(path), REPORT_DIR "/%d.json", REPORT_SLOTS + 1);
    check(access(path, F_OK) != 0, "and no more than fit");
}

/* what post_test.py runs, on the card it has set up */
static int post_report(const char *note)
{
    int sent;

    debuglog_init("card");
    if (note && !hiby_report_save(note))
        return 2;
    sent = hiby_report_send();
    return sent > 0 ? 0 : sent ? 3 : 1;
}

static int sign_in(void)
{
    char code[16];
    int key = 0;

    debuglog_init("card");
    if (!hiby_report_ask_code(code, sizeof(code)))
        return 2;
    puts(code);
    for (int i = 0; i < 10 && !key; i++)
        key = hiby_report_ask_key();
    return key > 0 ? 0 : 1;
}

int main(int argc, char **argv)
{
    if (argc > 2)
        return post_report(argv[2]);
    if (argc > 1)
        return strcmp(argv[1], "send") ? sign_in() : post_report(NULL);
    test_sessions();
    test_log();
    test_mask();
    test_report();
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
