# Setup for display_bench.txt: a shortcut straight to the benchmark, and no
# reports left from another run.
rm -rf "$DISK/display_bench"
cat > "$DISK/.rockbox/shortcuts.txt" <<CFG
[shortcut]
type: debug
data: Display benchmark
name: Display benchmark
CFG
cat > "$DISK/.rockbox/config.cfg" <<CFG
root menu order: shortcuts, files, settings
CFG
