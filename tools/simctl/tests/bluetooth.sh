# Setup for bluetooth.txt: Bluetooth first in the main menu, and nothing to
# resume, so the run starts on the menu.
rm -f "$DISK"/.rockbox/.playlist_control* "$DISK/.rockbox/.resume.cfg" \
      "$DISK/.rockbox/most-recent.bmark"
cat > "$DISK/.rockbox/config.cfg" <<CFG
root menu order: bluetooth, files, settings
CFG
