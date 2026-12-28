# Wi-Fi

Settings > **Wi-Fi** brings the R1's radio up the way HiBy OS does: `wpa_supplicant`
joins a network and `udhcpc` asks it for an address. The chip is powered
only while Wi-Fi is on. It needs this fork's bootloader (`r1.upt` from the same
release): an older one takes the chip away from its driver before Rockbox starts,
and Wi-Fi then says it is unavailable. Nothing listens on the network - Rockbox only ever
talks out.

* **Wi-Fi: On/Off** - select to switch it. It comes back the way it was left: on
  when the player was switched off, it is brought up again at the next start and
  joins a saved network that is in range, the last one joined first. The radio is
  the biggest battery cost the player has, so leave it off when nothing needs it.
* **Network** - select to scan. Pick a network to join; a secured one asks for its
  password on the keyboard. Saved networks are starred and are joined on their own
  next time Wi-Fi comes on. Long-press a saved one to forget it. A password that
  fails is not kept.
* **IP Address** - what the network gave the player.
* **Update Rockbox** - see below.
* **Send Report** - the logs, sent to a private GitHub repo or a laptop:
  [Logs and reports](reports.md).

The status bar and the playing screen show it beside the Bluetooth rune: grey off,
white on, blue once a network is joined (`%WF` in a skin: off, on, joined).

If the radio does not come up, the reason is written to `rockbox-wifi-debug.log` in
the root of the card.

## Updating over Wi-Fi

**Update Rockbox** asks GitHub which release of this fork is the latest. If it is
not the one installed, it offers it, downloads `rockbox-hibyr1-<version>-sdcard.zip`
(about 30 MB: firmware, fonts, themes), unpacks it over the card and restarts.
Playback stops while it works. Settings, the database and music are not in the
archive and stay as they are. A download that fails or is cut short changes nothing.
When it says it failed, what it asked GitHub and what came back are in
`rockbox-wifi-debug.log` in the root of the card. It talks to GitHub with the
curl in `.rockbox/lib/` (`tools/rbcurl`), since the player's own `wget` cannot:
a card from before it was added needs one update by hand.

The player only needs a way out to the internet, so either of these works:

* **iPhone** - turn on Personal Hotspot (with *Maximise Compatibility*: the R1 is
  2.4 GHz only) and join it from **Network**.
* **Laptop** - join the same Wi-Fi as the laptop, or the laptop's own hotspot.

To install a build that is not a release - one made on the laptop, or downloaded
from CI - serve the zip from the laptop and tell the player where it is:

```sh
python3 -m http.server 8000        # in the folder holding rockbox.zip
```

and put the address in `/.rockbox/update.url`, one line:

```
http://192.168.1.20:8000/rockbox.zip
```

A second line, if there is one, is the SHA-256 the zip must have (`sha256sum
rockbox.zip` on the laptop, lower case as printed); a download that does not match
is thrown away. Without it the player installs whatever that address serves.

```
http://192.168.1.20:8000/rockbox.zip
9f86d081884c7d659a2feac5c3f1e0a8b4f1b2b0b822cd15d6c15b0f00a08f3e
```

While that file exists **Update Rockbox** installs from it, whatever the version;
delete it to go back to releases.

A release only comes from a server whose certificate `curl` has checked against
`.rockbox/lib/cacert.pem`, so a network cannot swap it for something else; the clock has
to be about right for that. The zip itself is not signed. An `http://` address in
`update.url` is not checked at all: put the SHA-256 on the second line.

Networks and passwords are kept by `wpa_supplicant` in `/.rockbox/wifi.conf`, in plain
text, like HiBy OS keeps its own. The passwords are never in a log or a report.

Wi-Fi is at the top of Settings. To put it on the main menu as well, show it in
Settings > Controls > Main Menu Layout.

![Settings, Bluetooth at the top (the simulator has no Wi-Fi)](screenshots/settings-top.png)

This is the base for internet radio, clock sync and the rest of [#29](https://github.com/WillNHT/rockbox-hiby-r1/issues/29).
