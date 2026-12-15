#!/usr/bin/env bash
# Turn phone videos of the teacher into clips the device can play.
#
#   tools/make_clips.sh INPUT_FOLDER [OUTPUT_FOLDER]        default output: sdcard/clips
#
# Best: three short videos per word. The 2 second pauses are added for you:
#   banana_1.mov (slow)   banana_2.mov (smooth)   banana_3.mov (natural)
# Or one video per word with all three repetitions and the pauses already in it:  banana.mov
# Use underscores for spaces: teddy_bear_1.mov
set -euo pipefail
IN=${1:?usage: make_clips.sh INPUT_FOLDER [OUTPUT_FOLDER]}
OUT=${2:-$(dirname "$0")/../sdcard/clips}
FPS=12          # must match FPS in firmware/main/clip.c
RATE=16000
QUALITY=${QUALITY:-6}   # 2 is best, 31 is smallest
PAUSE=${PAUSE:-2}
MAX_FRAME=92160 # the player's buffer is 96 KB
mkdir -p "$OUT"
tmp=$(mktemp -d); trap 'rm -rf "${tmp:?}"' EXIT
shopt -s nullglob nocaseglob

seconds() { ffprobe -v error -show_entries format=duration -of csv=p=0 "$1"; }
FIT="fps=$FPS,scale=320:480:force_original_aspect_ratio=increase:flags=lanczos,crop=320:480"

# convert FILE PAUSE_SECONDS OUTPUT: one part, padded with a still frame and silence to a whole number of frames
convert() {
    local total
    total=$(python3 -c "import math,sys; print(math.ceil((float(sys.argv[1])+float(sys.argv[2]))*$FPS)/$FPS)" "$(seconds "$1")" "$2")
    ffmpeg -nostdin -v error -y -i "$1" -t "$total" \
        -vf "$FIT,tpad=stop_mode=clone:stop_duration=$(python3 -c "print($2+1)")" \
        -af "aresample=$RATE,loudnorm=I=-16:TP=-1.5,aresample=$RATE,apad" -ac 1 \
        -c:v mjpeg -huffman default -q:v "$QUALITY" -pix_fmt yuvj420p -c:a pcm_s16le -f matroska "$3"
    echo "$total"
}

finish() { # WORD JOINED_FILE REP_TIMES
    ffmpeg -nostdin -v error -y -i "$2" -map 0:v -c:v copy -f mjpeg "$OUT/$1.mjpeg" -map 0:a -c:a pcm_s16le "$OUT/$1.wav"
    echo "$3" > "$OUT/$1.reps"
    python3 - "$OUT/$1.mjpeg" "$1" $MAX_FRAME <<'PY'
import sys
data = open(sys.argv[1], "rb").read()
sizes, start = [], 0
while (end := data.find(b"\xff\xd9", start)) >= 0:
    sizes.append(end + 2 - start)
    start = end + 2
print(f"{sys.argv[2]}: {len(sizes)} frames, {len(data) / 1e6:.1f} MB, largest frame {max(sizes) / 1024:.0f} KB")
if max(sizes) > int(sys.argv[3]):
    sys.exit("  Too detailed for the device. Run again with a higher number, for example:  QUALITY=10 tools/make_clips.sh ...")
PY
}

found=0
for first in "$IN"/*_1.{mov,mp4,m4v,mkv,webm}; do
    base=${first%_1.*}; word=$(basename "$base" | tr '[:upper:]' '[:lower:]')
    list=$tmp/$word.txt; reps=""; at=0; : > "$list"
    for n in 1 2 3; do
        part=("$base"_$n.{mov,mp4,m4v,mkv,webm})
        [ ${#part[@]} -ge 1 ] || { echo "$word: part $n is missing, skipped"; continue 2; }
        length=$(seconds "${part[0]}")
        total=$(convert "${part[0]}" "$([ $n -lt 3 ] && echo "$PAUSE" || echo 0.3)" "$tmp/$word$n.mkv")
        reps+="$(python3 -c "print(round($at*1000), round(($at+$length)*1000))") "
        at=$(python3 -c "print($at+$total)")
        echo "file '$tmp/$word$n.mkv'" >> "$list"
    done
    ffmpeg -nostdin -v error -y -f concat -safe 0 -i "$list" -c copy "$tmp/$word.mkv"
    finish "$word" "$tmp/$word.mkv" "$reps"
    found=1
done
for video in "$IN"/*.{mov,mp4,m4v,mkv,webm}; do
    name=$(basename "${video%.*}" | tr '[:upper:]' '[:lower:]')
    [[ $name =~ _[123]$ ]] && continue
    total=$(convert "$video" 0 "$tmp/$name.mkv")
    # Where each repetition falls is unknown here, so the stars fill in equal thirds.
    finish "$name" "$tmp/$name.mkv" "$(python3 -c "t=$total*1000; print(0, round(t/3), round(t/3), round(2*t/3), round(2*t/3), round(t))")"
    found=1
done
[ $found = 1 ] || { echo "No videos found in $IN"; exit 1; }
echo "Copy $OUT to the microSD card as a folder named 'clips'."
