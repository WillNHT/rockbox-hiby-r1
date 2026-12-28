#!/bin/bash
# Something on the card to look at: the simulator's test library, and a
# little of everything else the menus lead to.
#
#   card.sh simdisk
set -eu
DISK=${1:?usage: card.sh simdisk}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)

# A tone that fits an AAC frame exactly (44100 / 1024 * 10, and at half the
# rate too) encodes to the same frame over and over: the whole library packs down to next to nothing.
export TONE=430.6640625

sh "$ROOT/tools/simctl/fixtures.sh" "$DISK"

tone() # file seconds [metadata...], in the background
{
  local file=$1 secs=$2
  shift 2
  mkdir -p "$(dirname "$file")"
  ffmpeg -nostdin -loglevel error -y -f lavfi \
    -i "sine=frequency=$TONE:duration=$secs" -ar 22050 -ac 1 -c:a aac -b:a 24k "$@" "$file" &
}

cover() # file seed
{
  ffmpeg -nostdin -loglevel error -y -f lavfi \
    -i "gradients=s=300x300:n=4:seed=$2:type=$(($2 % 4))" -frames:v 1 "$1"
}

seed=1
while IFS='|' read -r author title chapters; do
  dir="$DISK/Audiobooks/$author - $title"
  for i in $(seq 1 "$chapters"); do
    tone "$dir/0$i.m4a" $((300 + i * 60)) -metadata artist="$author" \
      -metadata album="$title" -metadata title="Chapter $i" -metadata track="$i"
  done
  cover "$dir/cover.jpg" $seed
  seed=$((seed + 1))
done <<'BOOKS'
Ann Leckie|Ancillary Justice|4
Frank Herbert|Dune|5
Ursula Le Guin|The Dispossessed|3
BOOKS

for station in "Late Night" "Field Tapes"; do
  tone "$DISK/radio/$station/set-01.m4a" 900 -metadata title="$station, set 1"
  tone "$DISK/radio/$station/set-02.m4a" 720 -metadata title="$station, set 2"
  cover "$DISK/radio/$station/cover.jpg" $seed
  seed=$((seed + 1))
done
mkdir -p "$DISK/radio/Groovy Baby"
echo "artist: blink-182, AURORA" > "$DISK/radio/Groovy Baby/station.cfg"

wait

# Lyrics, for the first track of the first album in the list: a line every
# four seconds, saying which it is.
lrc=$(find "$DISK/Music" -name '01 *.m4a' | LC_ALL=C sort | head -n 1)
for i in $(seq 0 40); do
  printf '[%02d:%02d.00]Sample lyric line %d\n' $((i * 4 / 60)) $((i * 4 % 60)) $((i + 1))
done > "${lrc%.m4a}.lrc"
