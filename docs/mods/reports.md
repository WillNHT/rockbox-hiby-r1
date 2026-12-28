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

Nothing is written while a computer has the card over USB. What is typed on the keyboard
is not logged.

## Send Report

Settings > Wi-Fi > **Send Report** asks what went wrong, one line, and packs the end of
those logs with the kernel's log, the running processes and `config.cfg`. Nothing is sent
unless you ask. With no network the report waits in `.rockbox/reports` (up to five; the
oldest makes room) and goes out the next time Wi-Fi joins a network.

Before it is written, the player blots out:

* Wi-Fi passwords, and anything that looks like a GitHub token
* network names, yours and the neighbours'
* hardware addresses, all but the last two pairs
* IPv6 addresses

It keeps what is needed to find a bug: the paths of the tracks played, the names of
Bluetooth devices, local addresses such as `192.168.1.20`, and what you typed. So send
reports to a **private** repo. The log files on the card are not blotted: do not paste
them into a public issue.

### To GitHub

1. Make a private repo for them, such as `r1-reports`.
2. In GitHub, Settings > Developer settings > Fine-grained tokens, make a token:
   *Only select repositories* with that one repo, *Issues: Read and write*, nothing else,
   and an expiry date.
3. Put this in `/.rockbox/report.conf` on the card:

   ```
   url = "https://api.github.com/repos/<you>/r1-reports/issues"
   header = "Authorization: Bearer github_pat_..."
   ```

Each report opens an issue there.

The token is in plain text on the card, like the Wi-Fi passwords. Whoever has the card can
read the reports in that repo and add or edit them, and nothing more: that is why it must
be a repo of its own and never one with code in it. If the card is lost, delete the token.
The player only sends it over HTTPS to a server whose certificate it has checked, and it
is never in a log or a report.

### To a laptop

On a laptop on the same network, with
[`receive.py`](https://github.com/WillNHT/rockbox-hiby-r1/blob/master/tools/r1_report/receive.py):

```sh
python3 receive.py        # saves report-<time>.md where it runs
```

and one line in `report.conf`, with the laptop's address:

```
url = "http://192.168.1.20:8000/"
```

The laptop's firewall has to let port 8000 in, and a guest network that keeps its devices
apart will not work. It goes unencrypted, so use a network you trust.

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
