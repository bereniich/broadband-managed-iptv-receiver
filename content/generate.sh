#!/usr/bin/env bash
# SRV-GEN — content generator (SPECIFICATION.md, Sections 4.7.2 and 5.2.1).
#
# Generates the clear content of the reference set and of the test set with
# FFmpeg. The protected files (svc-3.enc.ts, svc-4.enc.ts,
# test/svc-4.altpid.enc.ts) are made from the clear ones by the packaging tool
# build/bin/package_ts (SRV-PKG, Section 4.7.3), not by this script.
#
# Usage: content/generate.sh FILMS_DIR  (from any directory)
#
# The picture and sound of each service come from a film of the Blender Foundation
# (CC BY, Section 4.7.2), read from FILMS_DIR. The films are not part of the
# repository: README.md names their download addresses and SHA-256; this script
# checks the SHA-256 of every film before it uses it.
#
# Service names and program titles are read from content/services.json.
# Every file is written under a temporary name and renamed when complete, so an
# interrupted run never leaves a truncated content file.
set -euo pipefail

CONTENT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SERVICES="${CONTENT_DIR}/services.json"
FONT=/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf
DURATION=600   # D-09: 10-minute files

die() { echo "generate.sh: $*" >&2; exit 1; }

[[ $# -eq 1 ]] || die "usage: content/generate.sh FILMS_DIR"
FILMS_DIR="$(cd "$1" 2>/dev/null && pwd)" || die "no such directory: $1"

# Section 4.7.2: film of each service (file in FILMS_DIR, SHA-256 of that file).
declare -A FILM=(
    [svc-1]=big_buck_bunny_720p_h264.mov     # Big Buck Bunny (2008)
    [svc-2]=Sintel.2010.720p.mkv             # Sintel (2010)
    [svc-3]=tears_of_steel_720p.mov          # Tears of Steel (2012)
    [svc-4]=elephantsdream-720-h264-st-aac.mov   # Elephants Dream (2006)
)
declare -A FILM_SHA256=(
    [svc-1]=45c8bafeb9a53df7f491198d2e71529701bcf1cd51805782089fac1d32869f9b
    [svc-2]=f12c070e295b38cfc94ebd61ac3357c3bac82d1015985f1e8da93a4c6496c46d
    [svc-3]=efa9062d9cdb7a338e40ad530dfdf234806743f29ae6a1a136b97ece4e588e8f
    [svc-4]=6fc295e0e92835316ec95929ccfc664b05ed2434f673e6f5e684f98f7558a547
)

for tool in ffmpeg ffprobe python3 sha256sum; do
    command -v "$tool" >/dev/null || die "missing tool: $tool"
done
[[ -f "$FONT" ]] || die "missing font $FONT (package fonts-dejavu-core)"
[[ -f "$SERVICES" ]] || die "missing $SERVICES"
mkdir -p "${CONTENT_DIR}/test"
for id in svc-1 svc-2 svc-3 svc-4; do
    film="${FILMS_DIR}/${FILM[$id]}"
    [[ -f "$film" ]] || die "missing film of $id: $film (see README.md)"
    echo "checking SHA-256 of ${FILM[$id]}"
    [[ "$(sha256sum < "$film" | cut -d' ' -f1)" == "${FILM_SHA256[$id]}" ]] \
        || die "SHA-256 of $film differs from the expected ${FILM_SHA256[$id]}"
done

# Prints number, name, program title 1 and program title 2 of a service, one per line.
service_fields() {
    python3 -c '
import json, sys
services = {s["service_id"]: s for s in json.load(open(sys.argv[1]))["services"]}
s = services[sys.argv[2]]
if len(s["programs"]) != 2:
    sys.exit("services.json: %s must have exactly 2 programs" % sys.argv[2])
print(s["number"]); print(s["name"])
for p in s["programs"]:
    print(p["title"])
' "$SERVICES" "$1"
}

# Texts go into an FFmpeg filter script inside single quotes: reject characters
# that would need escaping there.
check_text() {
    [[ "$1" =~ ^[A-Za-z0-9\ ._-]+$ ]] || die "unsupported characters in text: '$1'"
}

# Writes the video filter of Section 4.7.2: the film fitted into 1280x720 (black bars for other
# aspect ratios) at 25 fps from content time 0, then service name, program title and time code.
write_filter() {  # <file> <name> <title 1> <title 2>
    local style="fontfile=${FONT}:fontsize=48:fontcolor=white:box=1:boxcolor=black:boxborderw=8:x=40"
    cat > "$1" <<EOF
setpts=PTS-STARTPTS,
scale=1280:720:force_original_aspect_ratio=decrease,
pad=1280:720:(ow-iw)/2:(oh-ih)/2:color=black,
setsar=1,
fps=25,
drawtext=${style}:y=40:text='$2',
drawtext=${style}:y=110:text='$3':enable='lt(t,300)',
drawtext=${style}:y=110:text='$4':enable='gte(t,300)',
drawtext=${style}:y=180:text='%{eif\:floor(t/60)\:d\:2}\:%{eif\:mod(floor(t),60)\:d\:2}'
EOF
}

# Common settings of Section 4.7.2.
VIDEO_ENC=(-c:v libx264 -profile:v high -preset veryfast -b:v 2500k -maxrate 2500k -bufsize 2500k
           -g 25 -keyint_min 25 -sc_threshold 0 -flags +cgop)
AUDIO_ENC=(-c:a aac -b:a 128k -ar 48000 -ac 2)
MUX=(-f mpegts -muxrate 3500k -pat_period 0.09 -t "$DURATION")

# generate <service_id> <output relative to content/> <with video: 1|0> [extra mux options...]
generate() {
    local service_id=$1 out=$2 with_video=$3
    shift 3
    local fields number name title1 title2
    fields="$(service_fields "$service_id")" || die "cannot read $service_id from services.json"
    { read -r number; read -r name; read -r title1; read -r title2; } <<< "$fields"
    for t in "$name" "$title1" "$title2"; do check_text "$t"; done

    local film="${FILMS_DIR}/${FILM[$service_id]}"
    local target="${CONTENT_DIR}/${out}"
    local tmp="${target%/*}/.tmp-${target##*/}"
    local filter
    filter="$(mktemp)"
    write_filter "$filter" "$name" "$title1" "$title2"

    # The film is looped, so that a film shorter than 600 s still fills the file (Section 4.7.2).
    local inputs=(-stream_loop -1 -i "$film") maps=() venc=()
    if [[ "$with_video" == 1 ]]; then
        maps+=(-map 0:v:0 -map 0:a:0 -filter_script:v "$filter")
        venc=("${VIDEO_ENC[@]}")
    else
        maps+=(-map 0:a:0)
    fi
    maps+=(-af "asetpts=PTS-STARTPTS")

    echo "generating ${out} (${service_id}, ${name}, ${FILM[$service_id]}$([[ $with_video == 1 ]] || echo ', no video'))"
    ffmpeg -hide_banner -loglevel error -nostdin -y "${inputs[@]}" "${maps[@]}" \
        "${venc[@]}" "${AUDIO_ENC[@]}" "${MUX[@]}" "$@" "$tmp"
    mv -f "$tmp" "$target"
    rm -f "$filter"
}

start=$SECONDS
# Reference set (Section 5.2.1): program number 1, PMT PID 4096, video 256, audio 257.
for n in 1 2 3 4; do
    generate "svc-$n" "svc-$n.ts" 1 -mpegts_service_id 1
done
# Test set (Section 5.2.1).
# The audio-only file takes the soundtrack of Sintel (the film of svc-2): the looped soundtrack of Big
# Buck Bunny gives an audio-only file of only 599.872 s with these settings, outside 600 +/- 0.1 s
# (TST-301). The file is still served as svc-1 by server/config.test.json (Section 5.2.1).
generate svc-2 test/novideo.ts 0 -mpegts_service_id 1
ALT_PIDS=(-mpegts_service_id 2 -mpegts_pmt_start_pid 0x0300 -mpegts_start_pid 0x0401)
generate svc-2 test/svc-2.altpid.ts 1 "${ALT_PIDS[@]}"
generate svc-4 test/svc-4.altpid.ts 1 "${ALT_PIDS[@]}"

echo "done in $(( SECONDS - start )) s. Next: package svc-3.ts, svc-4.ts and test/svc-4.altpid.ts" \
     "with build/bin/package_ts (Section 4.7.3)."
