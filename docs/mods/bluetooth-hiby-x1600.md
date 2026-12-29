# Bluetooth Support for Hosted Hiby Rockbox Build

This build integrates [bidhata's patches](https://github.com/bidhata/hiby-r1-rockbox-bt) and drives the standard BlueZ (`bluetoothctl`) and bluealsa (`bluealsa-cli`) tools instead of HiBy's proprietary `sys_server`.

## Using it

Everything is under **Settings → Bluetooth**, laid out like a phone's (Settings → Controls → Main Menu Layout puts it on the main menu as well):

*   **Bluetooth: On / Off** - select to switch. Turning it on reconnects the last headset that played.
*   **Devices** - a page of its own, with what is connected after the name. On it:
*   **Paired Devices** - select one to connect. What a device is doing comes before its name, so a long name cannot push it off the row: `Pairing...`, `Connecting...`, `Connected 80%:` when the headset reports its battery. Select a connected one, or long-press any paired device, for its page.
*   **Other Devices** - found while this page is open (`Searching...`). Select one to pair and connect; the search pauses while it does. Searching takes the radio from whatever plays over it, so while a headset or a sender is connected it does not start by itself: select `Not searching` to start it, and expect the audio to stutter until you leave the page. A device that shows a code asks you to confirm it; one that wants a PIN gets `0000`. Only classic Bluetooth is searched, which is what audio uses: beacons, watches and the like are not listed.
*   **Forget All Devices** - at the bottom of the Devices page.
*   **Wired Sync Offset**, **Calibrate Dual Output**, **Wired Level**, and **Music Ducking** while receiving - on the main page.

![The Bluetooth screen](screenshots/bluetooth-screen.png)
![A connected headset's page](screenshots/bluetooth-device.png)

A device's page shows its status, codec, sample rate and battery, and has **Connect/Disconnect** and **Forget This Device**. Select the codec to change it; playback pauses for the switch and carries on afterwards.

The quickscreen's **Sound** page has a Bluetooth on/off toggle in its bottom slot.

Headset buttons work as media keys. Earbuds put back in the case and taken out again reconnect on their own.

**Volume:** the player's volume moves the headset and the jack alike, dB for dB: the top of its range is all the headset has, the bottom is silence. The player turns the audio down before it sends it, so it works on headsets that take no volume from a player (they used to play at full level). Each time a headset connects its own volume is put at its top; its own volume buttons then turn down the headset alone, and no longer move the player's volume.

**Dual output** (the jack playing beside a headset): **Wired Level** sets the jack against the headset, 0-100%, the volume moving both. It is also on the quickscreen, Playback → Bluetooth → Bluetooth Mix, down.

### Calibrating dual output

A headset plays later than the player can tell, each model by its own amount, so the jack is held back to match. **Calibrate Dual Output** sets by how much, by ear:

1.  Connect the headset, plug in the wired output, and select it. The music pauses and both play a metronome, 120 beats a minute in fours, beat one higher and louder.
2.  Give it a few seconds, then move the value until the two clicks are one. The row says which way it went: `wired later` or `wired earlier` than when you started. Go in steps of 5 ms; a change is heard within a second.
3.  Check that beat one falls together too. If the beats line up but the high clicks do not, it is a whole beat (500 ms) or more off.
4.  Select to keep it, or go back to leave it as it was. The music carries on.

The value is **Wired Sync Offset**, and each headset keeps its own.

![Calibrate Dual Output](screenshots/bluetooth-calibrate.png)

## How it behaves

*   Nothing Bluetooth does blocks the UI: the commands run on a thread of their own and the screen updates as they finish.
*   When the headset goes away (switched off, out of range), playback pauses and the jack takes over, as on a phone. A headset that disappears in the middle of a route falls back to the jack instead of crashing.
*   A Bluetooth command that hangs is stopped after ten seconds. If Bluetooth does not answer when it is turned on, its whole stack is started again: switching it off and on does what restarting the player did.
*   Bluetooth comes back on after a reboot if it was on. The stock bootloader suspends the stack at boot; turning Bluetooth on resumes it, so the custom bootloader is no longer required, only faster.

## Receiving audio

**Receive Audio: On** makes the player a Bluetooth speaker as well: a PC or phone can play to it, and its sound is mixed in with the music. While the sender plays, the music drops by **Music Ducking** (70% unless set otherwise, at the bottom of the screen); it comes back over half a second once the sender has been quiet for a second. The sender's own volume slider sets how loud it plays; its audio is played at twice the level it arrives at (+6 dB, clipped), because a PC at 100% was barely heard.

*   To pair a PC, open the Bluetooth screen with Receive Audio on and pair from the PC. The player is visible and accepts the pairing while the screen is open, with no code to confirm. It announces itself as headphones, which is the icon a PC gives it and what an iPhone needs before it lists it, and stays visible for as long as the screen is open. A PC that was paired when it still said loudspeaker may keep the old icon until the player is removed there and paired again.
*   After that, the PC connects on its own, and is heard within a few seconds. It shows as `(Receiving)` on the screen.
*   Tapping a paired PC or phone on the screen connects it as a sender, turning Receive Audio on if it was off, and leaves a connected headset where it is.
*   The sender's audio comes out wherever the music does: the jack, or the headset.
*   Transmitting to a headset keeps working with Receive Audio on: bluealsa runs both profiles in one daemon. They share one radio, so receiving beside an LDAC headset may stutter; a lower codec on the headset helps.

Switching it restarts bluealsa, which takes a few seconds: the row reads `Turning On...` / `Turning Off...` until it is done, and a connected headset drops for a moment and reconnects.

### What the sender plays, and its keys

The sender's track, as its media player reports it over AVRCP (BlueZ's `MediaPlayer1`, read with `dbus-send` every two seconds): title, artist, album, position, playing or paused, and its volume. An iPhone reports all of it; a Windows PC reports what apps that use its media controls play (Spotify, a browser, the stock player), and only its name otherwise.

The Now Playing screen has three layouts, picked by **Bluetooth View** (quickscreen → Playback → **Bluetooth**, up and down to cycle):

*   **Auto** (default): the player's own screen while only the player plays, the **Receiver** screen while only the sender does, **Both** while both do. With nothing playing the last one stays, so pausing does not swap the screen.
*   **Player**: the player's screen as before.
*   **Receiver**: the sender's screen, with nothing of the player's track on it: who is sending, its title wrapped over up to five rows, its artist, album and time, and `PC VOLUME`.
*   **Both**: the player's screen, with the sender's name and track in the band under the cover.

While the sender plays and the player does not, the keys work the sender, whatever the screen: POWER tap and a headset's play key are its play/pause, and the track keys and a headset's next/prev are its next and previous track. With nothing playing they stay with whichever played last. While the player plays they are the player's. The volume keys are always the player's volume, which the sender's audio goes through too.

Skin tags: `%?Bm<player|receiver|both>`, `%?Bs<stopped|playing|paused>`, `%Bt` title, `%Bb` the title (or the sender's name without one) wrapped to its viewport and sitting on its bottom edge, `%Ba` artist, `%Bl` album, `%Bn` the sender's name, `%Bv` its volume (%), `%Be` / `%Bd` elapsed and duration. Every Snappy skin but Snappy Radio has the Receiver and Both layouts. The Receiver layout keeps the peak meter in the band, and the sender's audio moves it.

### Latency: PC to player to headset

What the PC plays reaches a headset through two radio links and every buffer between them. The two links and the headset's own buffer are fixed; the player's part is kept short:

*   The receive ring is held under about 70 ms. The sender's clock is not the player's, and before, what it got ahead by piled up until the ring was full (about 190 ms, plus up to 200 ms waiting in the capture). Above the line one frame in 512 is dropped, which is not heard.
*   The capture holds at most 50 ms, down from 200.
*   While a sender is connected the headset's buffer is halved, about 93 ms instead of 186 at 44.1 kHz: the headset's audio is reopened when the sender comes and goes, a quarter-second gap. LDAC may stutter at the smaller buffer; SBC or AAC on the headset keeps it smooth and adds less delay of its own.

The debug log's `bt rx:` line says how much the capture and the ring hold.

![Receiver view](screenshots/bluetooth-receiver-view.png)
![Both view: the sender in the band](screenshots/bluetooth-both-view.png)
![Receiver and Both on Snappy Animated](screenshots/bluetooth-views-animated.png)

### Levels

*   **Levels:** quickscreen → Playback → **Bluetooth** → **Bluetooth Mix**. Up opens **PC Volume**, the sender's audio; right **Player Level**, the player's own audio, which the PC's never goes through; down **Wired Level**. Each opens a page of its own where up raises it and down lowers it; a tap in the middle goes back.
*   **Icon:** the Snappy skins show an arrow into a tray beside the rune: grey while Receive Audio waits for a sender, blue while one plays (`%?Br<off|waiting|receiving>`). In the WPS it sits under the rune, where the jack's speaker goes in dual output.

![Receive Audio on, with its duck depth](screenshots/bluetooth-receive.png)

## Debug log

What Bluetooth does goes into `rockbox-bt-debug.log` at the root of the SD card, with the rest of what the player writes down: [Logs and reports](reports.md).
