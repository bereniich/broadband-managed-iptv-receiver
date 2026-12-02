#!/usr/bin/env bash
# Installs the M15 system on Ubuntu 24.04 LTS (README "Prerequisites" and "Content"; SPECIFICATION.md
# Sections 2.2.8, 4.7.2, 4.7.3 and 5.2.1), from the repository root:
#   1. the apt packages and the Chromium snap of README "Prerequisites";
#   2. the Release build with CMake (build/bin/);
#   3. the four Blender films of Section 4.7.2, downloaded and checked by SHA-256;
#   4. the content: content/generate.sh, then build/bin/package_ts for the three protected files
#      (it reads each key from standard input, without echo: K3 for svc-3, K4 for both svc-4 files,
#      Section 5.2.2), or, with --content-from, a copy of the reference set of the demo laptop E3;
#   5. sha256sum -c content/SHA256SUMS.
#
# Usage: scripts/install.sh [--films DIR] [--content-from DIR]
#   --films DIR          where the films are kept (default: ~/m15-films)
#   --content-from DIR   copy the 10 content files from DIR (laid out as content/ is: *.ts and test/*.ts)
#                        instead of generating them; they must match content/SHA256SUMS
#
# Every step is skipped when its result is already there, so the script can be run again. It stops at
# the first error and names the step. The keys never come from a file and are never stored.
set -Eeuo pipefail

cd "$(dirname "$0")/.." || exit 1
REPO=$(pwd)
FILMS_DIR="$HOME/m15-films"
CONTENT_FROM=""
STEP="start"

die() { echo "install.sh: FAILED at step '$STEP': $*" >&2; exit 1; }
trap 'echo "install.sh: FAILED at step '"'"'$STEP'"'"': command \"$BASH_COMMAND\" exited with code $?" >&2' ERR
step() { STEP=$1; echo; echo "== $1"; }

while [ $# -gt 0 ]; do
    case "$1" in
        --films) [ $# -ge 2 ] || die "--films needs a directory"; FILMS_DIR=$2; shift 2 ;;
        --content-from) [ $# -ge 2 ] || die "--content-from needs a directory"; CONTENT_FROM=$2; shift 2 ;;
        -h|--help) sed -n '2,21p' "$0"; exit 0 ;;
        *) die "unknown option $1 (scripts/install.sh --help)" ;;
    esac
done

# ------------------------------------------------------------------ 1. packages
step "packages (README Prerequisites)"
if ! grep -q '^VERSION_ID="24.04"' /etc/os-release 2>/dev/null; then
    echo "install.sh: warning: this is not Ubuntu 24.04 LTS (HLR-20, D-12); continuing" >&2
fi
APT_PACKAGES=(build-essential cmake libssl-dev libgtest-dev python3 ffmpeg fonts-dejavu-core tcpdump xdotool curl
              nodejs unzip)
missing=()
for p in "${APT_PACKAGES[@]}"; do
    dpkg-query -W -f='${Status}' "$p" 2>/dev/null | grep -q "install ok installed" || missing+=("$p")
done
if [ ${#missing[@]} -gt 0 ]; then
    echo "installing: ${missing[*]}"
    sudo apt-get update
    sudo apt-get install -y "${missing[@]}"
else
    echo "all apt packages installed"
fi
if snap list chromium >/dev/null 2>&1; then
    echo "chromium snap installed"
else
    sudo snap install chromium
fi

# ------------------------------------------------------------------ 2. build
step "Release build (CMake)"
cmake -S middleware -B build -DCMAKE_BUILD_TYPE=Release > /dev/null
cmake --build build -j "$(nproc)"
for b in mw_server headend dtv-middleware package_ts; do
    [ -x "build/bin/$b" ] || die "build/bin/$b was not built"
done

# ------------------------------------------------------------------ 3. films
# File names and SHA-256 come from content/generate.sh (one source, Section 4.7.2).
sha_of_film() {  # <service id> -> expected SHA-256 of its film
    sed -n "/declare -A FILM_SHA256=/,/^)/s/^ *\[$1\]=\([0-9a-f]\{64\}\).*/\1/p" content/generate.sh
}
file_of_film() {  # <service id> -> file name of its film
    sed -n "/declare -A FILM=/,/^)/s/^ *\[$1\]=\([^ ]*\).*/\1/p" content/generate.sh
}
declare -A URL=(
    [svc-1]=https://download.blender.org/peach/bigbuckbunny_movies/big_buck_bunny_720p_h264.mov.zip
    [svc-2]=https://download.blender.org/durian/movies/Sintel.2010.720p.mkv.zip
    [svc-3]=https://download.blender.org/demo/movies/ToS/tears_of_steel_720p.mov
    [svc-4]=https://download.blender.org/ED/elephantsdream-720-h264-st-aac.mov
)
if [ -n "$CONTENT_FROM" ]; then
    step "films (skipped: --content-from)"
else
    step "films (Section 4.7.2) in $FILMS_DIR"
    mkdir -p "$FILMS_DIR"
    for id in svc-1 svc-2 svc-3 svc-4; do
        file=$(file_of_film "$id"); sha=$(sha_of_film "$id")
        [ -n "$file" ] && [ -n "$sha" ] || die "cannot read the film of $id from content/generate.sh"
        target="$FILMS_DIR/$file"
        if [ -f "$target" ] && [ "$(sha256sum < "$target" | cut -d' ' -f1)" = "$sha" ]; then
            echo "$file: present, SHA-256 OK"
            continue
        fi
        url=${URL[$id]}
        download="$FILMS_DIR/$(basename "$url")"
        echo "$file: downloading $url"
        curl -fL --retry 3 -C - -o "$download" "$url" || curl -fL --retry 3 -o "$download" "$url" \
            || die "download of $url failed"
        if [[ "$download" == *.zip ]]; then
            unzip -o -q "$download" -d "$FILMS_DIR" || die "cannot unpack $download"
        fi
        [ -f "$target" ] || die "$target is missing after the download"
        [ "$(sha256sum < "$target" | cut -d' ' -f1)" = "$sha" ] \
            || die "SHA-256 of $target differs from $sha (delete it and run again)"
        echo "$file: SHA-256 OK"
    done
fi

# ------------------------------------------------------------------ 4. content
CONTENT_FILES=(svc-1.ts svc-2.ts svc-3.ts svc-4.ts svc-3.enc.ts svc-4.enc.ts
               test/novideo.ts test/svc-2.altpid.ts test/svc-4.altpid.ts test/svc-4.altpid.enc.ts)
all_present() { for f in "${CONTENT_FILES[@]}"; do [ -s "content/$f" ] || return 1; done; }
if [ -n "$CONTENT_FROM" ]; then
    step "content: copy of the reference set from $CONTENT_FROM"
    mkdir -p content/test
    for f in "${CONTENT_FILES[@]}"; do
        [ -s "$CONTENT_FROM/$f" ] || die "$CONTENT_FROM/$f is missing"
        if [ "$(realpath "$CONTENT_FROM/$f")" != "$(realpath -m "content/$f")" ]; then
            cp "$CONTENT_FROM/$f" "content/$f"
        fi
    done
elif all_present; then
    step "content (skipped: all 10 files present)"
else
    step "content: content/generate.sh (about 6 minutes)"
    content/generate.sh "$FILMS_DIR"
    step "content: package_ts (keys from standard input)"
    package() {  # <clear> <encrypted> <key name>
        echo "Type $3 (32 hexadecimal characters, no echo) for content/$2:"
        build/bin/package_ts --in "content/$1" --out "content/$2" || die "package_ts for content/$2 failed"
    }
    package svc-3.ts svc-3.enc.ts K3
    package svc-4.ts svc-4.enc.ts K4
    package test/svc-4.altpid.ts test/svc-4.altpid.enc.ts K4
fi

# ------------------------------------------------------------------ 5. checksums
step "checksums: sha256sum -c content/SHA256SUMS"
[ -f content/SHA256SUMS ] || die "content/SHA256SUMS is missing (git pull)"
if sha256sum -c --quiet content/SHA256SUMS; then
    echo "content/SHA256SUMS: all 10 files OK (the reference set of E3, Section 5.2.1)"
elif [ -n "$CONTENT_FROM" ]; then
    die "the files of $CONTENT_FROM do not match content/SHA256SUMS"
else
    echo "install.sh: note: the generated content differs from the reference set of E3." >&2
    echo "FFmpeg does not produce the same bytes on every machine (Section 5.2.1), so this is expected" >&2
    echo "after a local generation. For recorded results, copy the E3 set: --content-from DIR." >&2
fi

echo
echo "install.sh: done in $REPO. Test: ctest --test-dir build --output-on-failure. Start: scripts/start.sh"
