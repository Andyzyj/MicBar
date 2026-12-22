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
cleanup() {
    local result=$?
    for pid in "$app_pid" "$pulse_pid"; do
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

wait_for() {
    local failure=$1
    shift
    for (( attempt = 0; attempt < 100; ++attempt )); do
        if "$@"; then return; fi
        sleep .1
    done
    printf 'Failed: %s\n' "$failure" >&2
    xdotool search --name '^MicBar' getwindowname %@ >&2 || true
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
    streams=$(micbar_streams) || return 1
    [[ -n $index && $streams == "$index" ]]
}

no_stream() {
    local streams
    streams=$(micbar_streams) || return 1
    [[ -z $streams ]]
}

micbar_streams() {
    pactl -f json list source-outputs | python3 -c '
import json
import sys

for stream in json.load(sys.stdin):
    if stream["properties"].get("application.name") == "MicBar":
        print(stream["source"])
'
}

app_exited() {
    ! kill -0 "$app_pid" 2>/dev/null
}

start_audio
"$app" > "$tmp/micbar.log" 2>&1 &
app_pid=$!
wait_for 'silent input appears in MicBar' has_status 无输入
wait_for 'MicBar records the default source' has_stream quiet_input
window=$(xdotool search --onlyvisible --name '^MicBar · 无输入$')
xdotool getwindowgeometry "$window" | grep -F '248x34'

pactl set-default-source tone_input
wait_for 'signal appears after switching defaults' has_status 有输入
wait_for 'capture follows the new default' has_stream tone_input

pactl set-source-mute tone_input 1
wait_for 'muted source appears as muted' has_status 已静音
wait_for 'muted source is released' no_stream
pactl set-source-mute tone_input 0
wait_for 'signal returns after unmute' has_status 有输入

pactl set-source-volume tone_input 0%
wait_for 'zero input volume appears without a signal' has_status '音量 0'
pactl set-source-volume tone_input 100%
wait_for 'signal returns when input volume is restored' has_status 有输入

pactl set-default-source test_sink.monitor
wait_for 'playback monitor is not treated as a microphone' has_status 未连接
wait_for 'playback monitor was not opened' no_stream
pactl set-default-source tone_input
wait_for 'signal returns on a microphone' has_status 有输入

xdotool mousemove --window "$window" 233 17 click 1
wait_for 'the close button leaves a restore control when no tray exists' has_status 已暂停
wait_for 'pausing releases the microphone' no_stream
"$app" --startup
wait_for 'a second login activation keeps the microphone paused' has_status 已暂停
"$app"
wait_for 'launching again restores the existing MicBar' has_status 有输入
wait_for 'relaunch opens just one capture stream' has_stream tone_input

kill "$pulse_pid"
wait "$pulse_pid" || true
pulse_pid=
wait_for 'server disconnect clears the signal' has_status 不可用
start_audio
wait_for 'MicBar reconnects to a restarted local audio server' has_status 无输入
wait_for 'capture uses the restarted server default' has_stream quiet_input

"$app" --quit
wait_for 'MicBar exits' app_exited
wait "$app_pid"
app_pid=
wait_for 'exit releases the microphone' no_stream
printf 'Linux GTK and PulseAudio integration passed.\n'
