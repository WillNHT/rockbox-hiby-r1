---
title: Logs and reports
---

# Logs and reports

What the player writes down for when something goes wrong, and how to get it off the
player without taking the card out.

## What is written

| File | What is in it |
| --- | --- |
| `rockbox-bt-debug.log` | Every start and how the session before it ended, the screens opened, the tracks played and their codec, Bluetooth, Wi-Fi, audio output, memory and battery every 5 minutes. At 512 KB it becomes `rockbox-bt-debug.old.log` and a new one starts. |
| `.rockbox/crash.log` | Each crash: the version, the time, the last 8 KB of what led up to it, and a backtrace. |
| `rockbox-wifi-debug.log` | The last failed Wi-Fi start or update. |

The last 8 KB, the trail, also has every action and every message on the screen. It is
kept in memory rather than on the card. When Rockbox is killed without a crash, the next
start finds it and puts it in the log. A reset loses it.

`last session:` in the log is one of:

* **clean** - switched off or restarted from the menu.
* **crashed** - `crash.log` has it.
* **killed** - Rockbox went but the player kept running: most likely out of memory.
* **the player was reset or lost power** - a freeze ended with the power button, an empty
  battery, or the kernel crashing.

Nothing is written while a computer has the card over USB. Of what is typed on the keyboard,
only the line for a report is logged.

## Send Report

Settings > Wi-Fi > **Send Report** asks what went wrong, one line, and packs the end of
those logs with the kernel's log, the running processes and `config.cfg`. It opens an
issue in [this repo](https://github.com/WillNHT/rockbox-hiby-r1/issues), in your name.
You need a GitHub account and nothing else.

The first time, the player shows a code. Open `github.com/login/device` on a phone or a
computer, sign in, type the code and allow it. The report goes out a few seconds later,
and from then on without a code.

![The notice, the code and the report sent](screenshots/send-report.png)

Nothing is sent unless you ask. With no network the report waits in `.rockbox/reports`
(up to five; the oldest makes room) and goes out the next time Wi-Fi joins a network. On a
player that has not signed in yet it waits for the next **Send Report**. GitHub can turn a
report down right after the sign-in and take it a little later, so the player tries for a
minute or so. What GitHub said is in `rockbox-bt-debug.log`, after `report:`.

### What is in it

**Anyone can read a report.** Before it is written, the player blots out:

* Wi-Fi passwords, its own GitHub key, and the cookies GitHub sends
* network names, yours and the neighbours'
* the names of Bluetooth devices
* hardware addresses, all but the last two pairs
* IPv6 addresses

It keeps what is needed to find a bug: the paths of the tracks played, the settings, local
addresses such as `192.168.1.20`, and what you typed. The log files on the card are not
blotted: do not paste them into an issue.

### The key

Signing in gives the player a key of its own, in `/.rockbox/report.key`, in plain text like
the Wi-Fi passwords. Whoever has the card can open and edit issues in this repo as you, and
nothing more: no code, no other repo. It is renewed as it is used, and lapses after six
months without a report; then there is a code again.

To sign a player out, revoke *Rockbox R1 reports* in GitHub under Settings > Applications >
Authorized GitHub Apps, which works for a lost card too, or delete `report.key`.

The player only talks to a server whose certificate it has checked, and the key is never in
a log, a report or a command line.

### Setting it up in a fork

Players sign in to a GitHub App, which has no server and no secret in the firmware:

1. Register one ([this link](https://github.com/settings/apps/new?name=Rockbox%20R1%20reports&url=https%3A%2F%2Fgithub.com%2FWillNHT%2Frockbox-hiby-r1&public=true&webhook_active=false&issues=write)
   fills in the form): repository permission *Issues: Read and write*, no webhook,
   **Enable Device Flow** ticked, *Any account*. It needs no private key.
2. Install it on the one repo reports go to.
3. Put its client ID in `REPORT_APP` and the repo in `REPORT_REPO`, in
   `apps/hiby_report.c`. The client ID is public.

## Reading a crash

The addresses mean something only with the symbols of the same build:
`rockbox-hibyr1-<version>-symbols.zip` from the release, or the *Hiby R1 symbols* artifact
of a CI run.

```sh
sudo apt install binutils-mipsel-linux-gnu
mipsel-linux-gnu-addr2line -f -e rockbox.elf 0x004a1b2c     # [0x...] on a rockbox line
mipsel-linux-gnu-addr2line -f -e aac.elf 0x1234             # (+0x...) on a codec's
```

`action 4/130` is a context and an action, counted from 0 in the enums of `apps/action.h`
at that version.
