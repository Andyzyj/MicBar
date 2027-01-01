#!/usr/bin/env bash
set -euo pipefail

if [[ ${1:-} != --session ]]; then
    root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
    archive=$(realpath -- "${1:-$root/dist/MicBar-Linux-$(uname -m).tar.gz}")
    exec xvfb-run -a dbus-run-session -- bash "$root/linux/test.sh" --session "$archive"
fi

tmp=$(mktemp -d /tmp/micbar-test.XXXXXX)
app_pid=
pulse_pid=
compositor_pid=
material_alpha=255
recorder=
second_recorder=
cleanup() {
    local result=$?
    for pid in "$recorder" "$second_recorder" "$app_pid" "$pulse_pid" "$compositor_pid"; do
        if [[ -n $pid ]]; then
            kill "$pid" 2>/dev/null || true
            wait "$pid" 2>/dev/null || true
        fi
    done
    if (( result != 0 )); then
        cat "$tmp"/*.log >&2
    fi
    rm -rf -- "$tmp"
}
trap cleanup EXIT

export GDK_BACKEND=x11
export XDG_CONFIG_HOME="$tmp/config" XDG_RUNTIME_DIR="$tmp/runtime"
export PULSE_SERVER="unix:$tmp/native" PULSE_CLIENTCONFIG="$tmp/client.conf"
mkdir -m 700 -- "$XDG_CONFIG_HOME" "$XDG_RUNTIME_DIR"
printf 'autospawn = no\n' > "$PULSE_CLIENTCONFIG"
tar -xzf "$2" -C "$tmp"
app="$tmp/MicBar"
preference="$XDG_CONFIG_HOME/io.github.andyzyj.MicBar/transparency"

wait_for() {
    local failure=$1
    local attempts=${MICBAR_TEST_ATTEMPTS:-100}
    shift
    for (( attempt = 0; attempt < attempts; ++attempt )); do
        if "$@"; then return; fi
        sleep .1
    done
    printf 'Failed: %s\n' "$failure" >&2
    xdotool search --name '^MicBar' getwindowname %@ >&2 || true
    if [[ -n ${window:-} ]]; then
        xwininfo -id "$window" >&2 || true
    fi
    pactl list short sources >&2 || true
    pactl list short source-outputs >&2 || true
    return 1
}

start_audio() {
    pulseaudio -n --daemonize=no --exit-idle-time=-1 --use-pid-file=false \
        --load="module-native-protocol-unix socket=$tmp/native auth-anonymous=1" >> "$tmp/pulse.log" 2>&1 &
    pulse_pid=$!
    wait_for 'isolated PulseAudio ready' audio_ready
    pactl load-module module-null-sink sink_name=test_sink >/dev/null
    pactl load-module module-remap-source master=test_sink.monitor source_name=quiet_input >/dev/null
    pactl load-module module-sine-source source_name=tone_input frequency=440 >/dev/null
    pactl set-default-source quiet_input
}

audio_ready() {
    pactl info >/dev/null 2>&1
}

has_status() {
    xdotool search --onlyvisible --name "^MicBar · $1$" >/dev/null 2>&1
}

has_stream() {
    local index streams
    index=$(pactl list short sources | awk -v name="$1" '$2 == name {print $1}') || return 1
    streams=$(streams_for "${2:-$app_pid}") || return 1
    [[ -n $index && $streams == "$index" ]]
}

no_stream() {
    local streams
    streams=$(streams_for "${1:-$app_pid}") || return 1
    [[ -z $streams ]]
}

streams_for() {
    pactl -f json list source-outputs | python3 -c '
import json
import sys

for stream in json.load(sys.stdin):
    if stream["properties"].get("application.process.id") == sys.argv[1]:
        print(stream[sys.argv[2]])
' "$1" "${2:-source}"
}

start_recording() {
    parec --raw --device="$1" > /dev/null 2>> "$tmp/parec.log" &
    local pid=$!
    printf -v "$2" '%s' "$pid"
    wait_for "external client records $1" has_stream "$1" "$pid"
}

stop_recording() {
    local pid=${!1}
    kill "$pid"
    wait "$pid" || true
    printf -v "$1" ''
    wait_for 'external client releases the source' no_stream "$pid"
}

source_muted() {
    LC_ALL=C pactl get-source-mute "$1" | grep -qsx "Mute: $2"
}

click_microphone() {
    xdotool mousemove --window "$window" 19 17 click 1
}

check_tone() {
    python3 - "$1" <<'PY'
import select
import subprocess
import sys
import time

with subprocess.Popen(["parec", "--raw", "--device=tone_input", "--format=s16le",
                       "--channels=1", "--rate=16000", "--latency-msec=50"], stdout=subprocess.PIPE, bufsize=0) as recorder:
    try:
        audio = bytearray()
        deadline = time.monotonic() + 5
        while len(audio) < 6400:
            if not select.select([recorder.stdout], [], [], max(0, deadline - time.monotonic()))[0]:
                sys.exit("Timed out waiting for the external recording")
            chunk = recorder.stdout.read(6400 - len(audio))
            if not chunk:
                sys.exit("The external recording ended unexpectedly")
            audio.extend(chunk)
    finally:
        recorder.terminate()
if any(audio) != (sys.argv[1] == "audible"):
    sys.exit("Unexpected signal in the external recording")
PY
}

app_exited() {
    ! kill -0 "$app_pid" 2>/dev/null
}

start_app() {
    "$app" >> "$tmp/micbar.log" 2>&1 &
    app_pid=$!
    wait_for "MicBar starts with status $1" has_status "$1"
    window=$(xdotool search --onlyvisible --name "^MicBar · $1$")
}

stop_app() {
    "$app" --quit
    wait_for 'MicBar exits' app_exited
    wait "$app_pid"
    app_pid=
}

has_pixel() {
    python3 - "$window" "$1" "$2" "$3" <<'PY'
import sys
from ctypes import CDLL, c_char_p, c_int, c_uint, c_ulong, c_void_p

x11 = CDLL("libX11.so.6")

def bind(name, restype, *argtypes):
    function = getattr(x11, name)
    function.restype = restype
    function.argtypes = argtypes
    return function

display = bind("XOpenDisplay", c_void_p, c_char_p)(None)
if not display:
    sys.exit("Could not open the Xvfb display")
image = bind("XGetImage", c_void_p, c_void_p, c_ulong, c_int, c_int, c_uint, c_uint, c_ulong, c_int)(
    display, int(sys.argv[1]), int(sys.argv[2]), int(sys.argv[3]), 1, 1, c_ulong(-1), 2
)
if not image:
    sys.exit("Could not sample the MicBar window")
pixel = bind("XGetPixel", c_ulong, c_void_p, c_int, c_int)(image, 0, 0)
bind("XDestroyImage", c_int, c_void_p)(image)
bind("XCloseDisplay", c_int, c_void_p)(display)
alpha = pixel >> 24
expected = sys.argv[4]
if expected.startswith("#"):
    rgb = int(expected[1:], 16)
    sys.exit(not alpha or any(abs(((pixel >> shift) & 255) - ((rgb >> shift) & 255) * alpha / 255) > 2
                              for shift in (16, 8, 0)))
sys.exit(abs(alpha - int(expected)) > 1)
PY
}

has_alpha() {
    has_pixel 100 28 "$(((material_alpha * $1 + 127) / 255))"
}

has_indicator() {
    case "$1" in
        on) has_pixel 30 10 '#ff9500' ;;
        off) has_pixel 30 10 '#f1f6fd' ;;
    esac
}

select_transparency() {
    local choice=$1
    shift
    xdotool mousemove --window "$window" 12 17 click 3 sleep .15 key --delay 40 Home Down Down Right
    xdotool key --delay 40 Home "$@" Return
    wait_for "transparency choice $choice is saved" grep -qsx "$choice" "$preference"
}

start_audio
start_app 无输入
wait_for 'MicBar records the default source' has_stream quiet_input
xdotool getwindowgeometry "$window" | grep -F '248x34'
wait_for 'the bar has an opaque fallback without a compositor' has_alpha 255
wait_for 'MicBar alone leaves the indicator off' has_indicator off
wait_for 'silent segments are blue gray' has_pixel 86 17 '#c1ccd9'
if command -v xcompmgr > /dev/null; then
    xcompmgr -n > "$tmp/compositor.log" 2>&1 &
    compositor_pid=$!
    material_alpha=195
    wait_for 'the glass material appears when compositing starts' has_alpha 255
    wait_for 'the glass is lighter along the top edge' has_pixel 100 2 '#fcfdfe'
fi
select_transparency 25 Down Down
wait_for '25% transparency leaves 75% opacity' has_alpha 191
select_transparency 50 Down Down Down
wait_for '50% transparency leaves 50% opacity' has_alpha 128
select_transparency 75 End
wait_for '75% transparency leaves 25% opacity' has_alpha 64
start_recording quiet_input recorder
wait_for 'another recorder lights the indicator even in silence' has_indicator on
has_alpha 64
stop_recording recorder
wait_for 'the indicator clears at fixed transparency' has_indicator off

stop_app
start_app 无输入
wait_for 'fixed transparency persists after restart' has_alpha 64
stop_app
printf '42\n' > "$preference"
start_app 无输入
wait_for 'an invalid transparency setting falls back to opaque' has_alpha 255
select_transparency auto
xdotool mousemove 1 100
sleep 1
MICBAR_TEST_ATTEMPTS=10 wait_for 'auto starts with full opacity' has_alpha 255
wait_for 'continuous silence makes the bar 35% opaque' has_alpha 89
xdotool mousemove --window "$window" 233 17
MICBAR_TEST_ATTEMPTS=10 wait_for 'entering over the button restores full opacity' has_alpha 255
xdotool mousemove --window "$window" 100 17
has_alpha 255
xdotool mousemove 1 100
MICBAR_TEST_ATTEMPTS=10 wait_for 'leaving the idle bar restores 35% opacity' has_alpha 89

start_recording tone_input recorder
wait_for 'another recorder on a non-default microphone is visible' has_indicator on
wait_for 'recording restores the idle bar to full opacity' has_alpha 255
has_status 无输入
has_stream quiet_input
pactl suspend-source tone_input 1
wait_for 'a suspended input is not active' has_indicator off
pactl suspend-source tone_input 0
wait_for 'a resumed non-default input is active' has_indicator on
sleep 3.2
has_alpha 255
start_recording quiet_input second_recorder
stop_recording recorder
has_indicator on
has_alpha 255
pactl move-source-output "$(streams_for "$second_recorder" index)" test_sink.monitor
wait_for 'recording a playback monitor leaves the indicator off' has_indicator off
sleep 1
has_alpha 255
wait_for 'the idle delay restarts when the last microphone is released' has_alpha 89
stop_recording second_recorder

pactl set-default-source tone_input
wait_for 'signal appears after switching defaults' has_status 有输入
wait_for 'capture follows the new default' has_stream tone_input
wait_for 'a signal restores the idle bar to full opacity' has_alpha 255
wait_for 'active segments are teal' has_pixel 86 17 '#00897d'
has_indicator off

pactl set-source-mute quiet_input 1
xdotool mousemove --window "$window" 19 17 mousedown 1 sleep .1
pactl set-default-source quiet_input
wait_for 'a muted device becomes the default during a press' has_status 已静音
xdotool mouseup 1 sleep .25
source_muted tone_input no
source_muted quiet_input yes
has_status 已静音
pactl set-default-source tone_input
wait_for 'the original microphone is active again' has_status 有输入
pactl set-source-mute quiet_input 0

xdotool mousemove --window "$window" 19 17 mousedown 1 sleep .1
pactl set-source-mute tone_input 1
wait_for 'an external mute takes effect during a press' has_status 已静音
xdotool mouseup 1 sleep .25
source_muted tone_input yes
source_muted quiet_input no
has_status 已静音
pactl set-source-mute tone_input 0
wait_for 'the externally muted microphone is restored' has_status 有输入

volume=$(pactl get-source-volume tone_input)
click_microphone
wait_for 'the microphone button mutes the default source' source_muted tone_input yes
wait_for 'the button shows the actual mute state' has_status 已静音
wait_for 'muting releases the level stream' no_stream
source_muted quiet_input no
check_tone silent
click_microphone
wait_for 'the microphone button unmutes the default source' source_muted tone_input no
wait_for 'the signal returns after clicking again' has_status 有输入
check_tone audible
[[ $(pactl get-source-volume tone_input) == "$volume" ]]
wait_for 'the test recording released the source' has_indicator off

pactl set-source-mute tone_input 1
wait_for 'muted source appears as muted' has_status 已静音
wait_for 'muted source is released' no_stream
start_recording tone_input recorder
wait_for 'another recorder on a muted source lights the indicator' has_indicator on
has_status 已静音
no_stream
pactl set-source-mute tone_input 0
wait_for 'signal returns after unmute' has_status 有输入
has_indicator on
stop_recording recorder
wait_for 'a signal alone does not keep the indicator lit' has_indicator off

pactl set-source-volume tone_input 0%
wait_for 'zero input volume appears without a signal' has_status '音量 0'
click_microphone
wait_for 'zero volume can still be muted' has_status 已静音
source_muted tone_input yes
click_microphone
wait_for 'unmuting preserves zero input volume' has_status '音量 0'
source_muted tone_input no
pactl set-source-volume tone_input 100%
wait_for 'signal returns when input volume is restored' has_status 有输入

pactl set-default-source test_sink.monitor
wait_for 'playback monitor is not treated as a microphone' has_status 未连接
wait_for 'playback monitor was not opened' no_stream
click_microphone
source_muted test_sink.monitor no
pactl set-default-source tone_input
wait_for 'signal returns on a microphone' has_status 有输入

start_recording tone_input recorder
wait_for 'an external recording is active before pausing' has_indicator on
xdotool mousemove --window "$window" 233 17 click 1
wait_for 'the close button leaves a restore control when no tray exists' has_status 已暂停
wait_for 'pausing releases the microphone' no_stream
wait_for 'pausing clears the indicator' has_indicator off
"$app" --startup
wait_for 'a second login activation keeps the microphone paused' has_status 已暂停
"$app"
wait_for 'launching again restores the existing MicBar' has_status 有输入
wait_for 'relaunch opens just one capture stream' has_stream tone_input
wait_for 'resuming discovers a recording already in progress' has_indicator on

kill "$pulse_pid"
wait "$pulse_pid" || true
pulse_pid=
wait "$recorder" || true
recorder=
wait_for 'server disconnect clears the signal' has_status 不可用
wait_for 'server disconnect clears the indicator' has_indicator off
start_audio
wait_for 'MicBar reconnects to a restarted local audio server' has_status 无输入
wait_for 'capture uses the restarted server default' has_stream quiet_input
start_recording quiet_input recorder
wait_for 'reconnection restores recording notifications' has_indicator on
stop_recording recorder
wait_for 'recording ends on the restarted server' has_indicator off
xdotool mousemove --window "$window" 100 17
sleep 3.2
wait_for 'the bar stays opaque while hovered past the delay' has_alpha 255
xdotool mousemove 1 100
MICBAR_TEST_ATTEMPTS=10 wait_for 'the elapsed delay dims the bar immediately on leaving' has_alpha 89

"$app" --hide
wait_for 'pausing an idle bar makes the restore control opaque' has_alpha 255
wait_for 'pausing the idle bar releases input' no_stream
"$app" --show
wait_for 'resuming restores silent input' has_status 无输入
has_alpha 255
last_pid=$app_pid
stop_app
wait_for 'exit releases the microphone' no_stream "$last_pid"
start_app 无输入
click_microphone
wait_for 'the new default microphone is muted' has_status 已静音
source_muted quiet_input yes
source_muted tone_input no
"$app" --hide
wait_for 'a muted bar can be paused' has_status 已暂停
source_muted quiet_input yes
"$app" --show
wait_for 'a muted bar can be restored without unmuting' has_status 已静音
stop_app
source_muted quiet_input yes
printf 'Linux GTK and PulseAudio integration passed.\n'
