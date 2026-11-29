#!/usr/bin/env bash
# Stops the system started by scripts/start.sh (NFR-12, HLR-23): P1 Chromium (the kiosk profile of
# start.sh), P2 DTV middleware, P3 head-end, P4 OTT MW server, in this order. P2 gets SIGTERM and up to
# 3 s for its orderly stop, in which it sends POST /stop for its head-end session (REQ-70, Section 4.2.5);
# a process that has not ended after its time gets SIGKILL. Exit code 1 if a process is left.
# The AppArmor profile of the Chromium snap does not accept signals from unconfined processes (issue #52),
# so the signals for Chromium are sent from inside the snap's confinement, with pkill from here as the
# fallback.
#
# Usage: scripts/stop.sh
set -u

CHROMIUM_PROFILE="$HOME/snap/chromium/common/m15-kiosk"   # as in scripts/start.sh

# send_pkill <signal> <pgrep arguments...>
send_pkill() {
    local signal=$1
    shift
    pkill "-$signal" "$@"
}

# send_chromium <signal> <pgrep arguments...>: the kiosk profile only. Inside the snap the pattern is
# written "di[r]", so that it never matches the command line of snap run and its shell, which contain it.
send_chromium() {
    if snap list chromium > /dev/null 2>&1; then
        snap run --shell chromium -c "pkill -$1 -f -- '--user-data-di[r]=$CHROMIUM_PROFILE'" 2> /dev/null
    fi
    send_pkill "$@" 2> /dev/null
}

# stop_matching <component> <seconds> <send function> <pgrep arguments...>
stop_matching() {
    local name=$1 seconds=$2 send=$3
    shift 3
    pgrep "$@" > /dev/null || { echo "stop.sh: $name not running"; return 0; }
    "$send" TERM "$@"
    for _ in $(seq 1 $(( seconds * 10 ))); do
        pgrep "$@" > /dev/null || { echo "stop.sh: $name stopped"; return 0; }
        sleep 0.1
    done
    "$send" KILL "$@"
    sleep 0.2
    echo "stop.sh: $name did not stop within $seconds s, killed"
}

# Process names are matched exactly (-x), so that the shell running this script never matches.
stop_matching "Chromium" 5 send_chromium -f -- "--user-data-dir=$CHROMIUM_PROFILE"
stop_matching "DTV middleware (dtv-middleware)" 3 send_pkill -x dtv-middleware
stop_matching "head-end (headend)" 3 send_pkill -x headend
stop_matching "OTT MW server (mw_server)" 3 send_pkill -x mw_server

LEFT=$( { pgrep -f -- "--user-data-dir=$CHROMIUM_PROFILE"; pgrep -x 'dtv-middleware|headend|mw_server'; } | tr '\n' ' ')
if [ -n "$LEFT" ]; then
    echo "stop.sh: FAILED: processes left: $LEFT" >&2
    exit 1
fi
echo "stop.sh: all components stopped"
