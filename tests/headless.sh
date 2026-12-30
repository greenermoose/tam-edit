#!/bin/sh
# The window on a real compositor, without touching the desktop: tam-pane runs
# on wlroots' headless backend with a private XDG_RUNTIME_DIR. At two scales
# the window opens, sleeps without waking, and closes.
#
#   tests/headless.sh EDITOR TAM_PANE
#
# Skipped (not failed) when the tam-pane build is missing. With PICTURES set to
# a folder, it leaves a picture for each scale there.
set -eu
edit=$(realpath "$1")
pane=$2
if [ ! -x "$pane" ]; then
    echo "headless: skipped (no tam-pane build at $pane)"
    exit 0
fi
pane=$(realpath "$pane")
document=${DOCUMENT:-$(realpath "$(dirname "$0")/../src/window.c")}

# Everything for one scale: its own folder, compositor and window.
one() {
    scale=$1
    dir=$(mktemp -d /tmp/tam-edit-headless.XXXXXX)
    chmod 700 "$dir"
    pid=
    window=
    # shellcheck disable=SC2154
    trap 'status=$?; [ -z "$window" ] || kill "$window" 2>/dev/null || :;
          [ -z "$pid" ] || kill "$pid" 2>/dev/null || :; wait; rm -rf "$dir"; exit $status' EXIT
    mkdir "$dir/config"
    cp "$document" "$dir/doc.c"
    printf 'tp.monitor{ output = "HEADLESS-1", mode = "1280x1000@60", position = "0x0", scale = %s }\n' \
        "$scale" > "$dir/pane.lua"
    unset TAM_EDIT_CONFIG_HOME WAYLAND_DISPLAY WAYLAND_SOCKET DISPLAY TAM_PANE_SOCKET TAM_PANE_BIN XDG_SESSION_ID TAM_UI
    export XDG_RUNTIME_DIR="$dir" XDG_CONFIG_HOME="$dir/config" XDG_STATE_HOME="$dir"
    export DBUS_SESSION_BUS_ADDRESS="unix:path=$dir/no-bus"
    WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 \
        "$pane" -d -c "$dir/pane.lua" > "$dir/log" 2>&1 &
    pid=$!
    until_true 'ls "$dir"/tam-pane/wayland-*.sock'
    socket=$(ls "$dir"/tam-pane/wayland-*.sock)
    display=${socket##*/}
    WAYLAND_DISPLAY=${display%.sock} HOME="$dir" "$edit" --gui "$dir/doc.c" 2> "$dir/err" &
    window=$!
    until_true 'grep -q "content visible.*app=org.tamlinux.Edit" "$dir/log"'

    # Idle means not waking at all, which is more than using no time.
    sleep 1
    before=$(wakes)
    sleep 1.5
    after=$(wakes)
    [ "$before" = "$after" ] || { echo "headless: woke $((after - before)) times while idle"; exit 1; }
    if [ -n "${PICTURES:-}" ]; then
        size=$(awk -v s="$scale" 'BEGIN { printf "%dx%d", 1280 / s, 1000 / s }')
        "$pane" msg -S "$socket" dispatch capture \
            "tam-shot -g '0,0 $size' $dir/p && mv $dir/p $dir/q" > /dev/null
        until_true '[ -s "$dir/q" ]'
        mv "$dir/q" "$PICTURES/window-$scale.png"
    fi
    "$pane" msg -S "$socket" dispatch close > /dev/null
    status=0
    wait "$window" || status=$?
    window=
    [ "$status" = 0 ] || { echo "headless: exit status $status"; cat "$dir/err"; exit 1; }
    echo "headless: scale $scale: opened, slept and closed"
}

wakes() { awk '/ctxt_switches/ { n += $2 } END { print n }' "/proc/$window/status"; }

# Wait for a condition, at most 10 seconds.
until_true() {
    tries=0
    until eval "$1" > /dev/null 2>&1; do
        tries=$((tries + 1))
        [ "$tries" -lt 200 ] || { echo "headless: never true: $1"; tail -5 "$dir/log"; cat "$dir/err" 2>/dev/null || :; exit 1; }
        sleep 0.05
    done
}

(one 1.0) & first=$!
(one 1.5) & second=$!
bad=0
wait "$first" || bad=1
wait "$second" || bad=1
exit "$bad"
