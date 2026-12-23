#!/usr/bin/env bash
# End-to-end test of the Open Screen backend on this machine, no phone needed:
#   1. starts titans-cast-receiver (backend=openscreen) on a real interface
#   2. checks the _googlecast._tcp advertisement with avahi-browse (if present)
#   3. casts a generated test video with Open Screen's cast_sender
#   4. checks over IPC that Titans saw the session start and end
#   5. stops Titans and checks no child process is left behind
#
# Needs: scripts/build.sh and scripts/bootstrap_openscreen.sh --with-sender
# Usage: scripts/e2e_openscreen.sh [interface]   (default: default-route iface)
# Video/audio go to SDL's offscreen/dummy drivers unless TITANS_E2E_SHOW=1.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${TITANS_BUILD_DIR:-${ROOT_DIR}/build}"
RECEIVER="${BUILD_DIR}/titans-cast-receiver"
SENDER="${TITANS_OPENSCREEN_SENDER:-${ROOT_DIR}/third_party/openscreen-src/openscreen/out/Release/cast_sender}"
IFACE="${1:-$(ip -4 route show default 2>/dev/null | awk '{for(i=1;i<=NF;i++) if($i=="dev"){print $(i+1); exit}}')}"
PORT="${TITANS_E2E_PORT:-8019}"

fail() { echo "[E2E] FAIL: $*" >&2; exit 1; }
pass() { echo "[E2E] ok: $*"; }

[ -x "${RECEIVER}" ] || fail "missing ${RECEIVER} (run scripts/build.sh)"
[ -x "${SENDER}" ] || fail "missing ${SENDER} (run scripts/bootstrap_openscreen.sh --with-sender)"
[ -n "${IFACE}" ] || fail "no network interface found; pass one as the first argument"
command -v ffmpeg >/dev/null || fail "ffmpeg is required to generate the test video"
IP4="$(ip -4 -o addr show dev "${IFACE}" | awk '{print $4}' | cut -d/ -f1 | head -1)"
[ -n "${IP4}" ] || fail "interface ${IFACE} has no IPv4 address"

WORK="$(mktemp -d -t titans-e2e.XXXXXX)"
RECEIVER_PID=""
cleanup() {
    if [ -n "${RECEIVER_PID}" ] && kill -0 "${RECEIVER_PID}" 2>/dev/null; then
        kill -TERM "${RECEIVER_PID}" 2>/dev/null || true
        wait "${RECEIVER_PID}" 2>/dev/null || true
    fi
    if [ "${TITANS_E2E_KEEP:-0}" = 1 ]; then echo "[E2E] logs kept in ${WORK}"; else rm -rf "${WORK}"; fi
}
trap cleanup EXIT

status() {
    python3 - "$WORK/ipc.sock" "$1" <<'EOF'
import json, socket, sys
path, field = sys.argv[1], sys.argv[2]
with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as c:
    c.settimeout(3); c.connect(path); c.sendall(b'{"command":"status"}')
    data = b"".join(iter(lambda: c.recv(4096), b""))
s = json.loads(data)["status"]
for part in field.split("."):
    s = s.get(part) if isinstance(s, dict) else None
print(json.dumps(s) if isinstance(s, (dict, list)) else s)
EOF
}

wait_for() { # wait_for <seconds> <field> <expected>
    local deadline=$((SECONDS + $1))
    while [ $SECONDS -lt $deadline ]; do
        [ "$(status "$2" 2>/dev/null || true)" = "$3" ] && return 0
        sleep 0.5
    done
    return 1
}

echo "[E2E] interface ${IFACE} (${IP4}), port ${PORT}, work dir ${WORK}"
ffmpeg -loglevel error -y -f lavfi -i testsrc=size=640x360:rate=30 \
    -f lavfi -i sine=frequency=440 -t 20 -c:v libx264 -pix_fmt yuv420p -c:a aac "${WORK}/test.mp4"

cat > "${WORK}/config.json" <<EOF
{"schema_version": 1, "receiver_name": "Titans E2E ${RANDOM}", "enabled": true,
 "network_interface": "${IFACE}", "cast_port": ${PORT}, "streaming_udp_port": 2350,
 "ipc_socket_path": "${WORK}/ipc.sock", "cert_dir": "${WORK}/certs",
 "backend": "openscreen", "logging_level": "info"}
EOF

if [ "${TITANS_E2E_SHOW:-0}" != 1 ]; then
    export SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy
fi
"${RECEIVER}" --config "${WORK}/config.json" > "${WORK}/receiver.log" 2>&1 &
RECEIVER_PID=$!

wait_for 15 state ready || { tail -20 "${WORK}/receiver.log" >&2; fail "receiver did not become ready"; }
pass "receiver ready (cast_receiver pid $(status openscreen.pid))"
wait_for 10 discovery.established True || fail "mDNS advertisement not established"
pass "advertised via $(status discovery.backend)"

NAME="$(python3 -c "import json;print(json.load(open('${WORK}/config.json'))['receiver_name'])")"
if command -v avahi-browse >/dev/null; then
    # Retry: avahi may briefly serve a cached TXT from a previous run (same
    # instance name, since the device id is stable).
    found=0
    for _ in 1 2 3 4 5 6 7 8 9 10; do
        # Capture first: with pipefail, grep -q closing the pipe early would
        # make the whole pipeline "fail" via SIGPIPE.
        browse="$(timeout 5 avahi-browse -rpt _googlecast._tcp 2>/dev/null || true)"
        if grep -qF "fn=${NAME}" <<<"${browse}"; then
            found=1; break
        fi
        sleep 1
    done
    [ "$found" = 1 ] || fail "avahi-browse did not find '${NAME}'"
    pass "avahi-browse resolves '${NAME}'"
fi

CERT="$(status openscreen.developerCertificate)"
timeout 20 "${SENDER}" -d "${CERT}" -c vp8 "${IP4}:${PORT}" "${WORK}/test.mp4" > "${WORK}/sender.log" 2>&1 &
SENDER_PID=$!
wait_for 15 state streaming || { tail -20 "${WORK}/sender.log" >&2; fail "session never started streaming"; }
pass "streaming session negotiated"
grep -q "Creating SDL texture" "${WORK}/receiver.log" || { sleep 3; grep -q "Creating SDL texture" "${WORK}/receiver.log"; } \
    || fail "receiver never decoded a video frame"
pass "video frames decoded and rendered"
wait "${SENDER_PID}" 2>/dev/null || true   # sender loops the file; timeout ends it
wait_for 10 state ready || fail "receiver did not return to ready after the sender left"
[ "$(status openscreen.sessionsStarted)" = "1" ] || fail "expected exactly 1 session"
pass "session ended cleanly"

kill -TERM "${RECEIVER_PID}"
wait "${RECEIVER_PID}" || fail "titans-cast-receiver exited with an error"
RECEIVER_PID=""
sleep 0.5
if pgrep -f -- "--friendly-name=${NAME}" >/dev/null || pgrep -f "avahi-publish.*fn=${NAME}" >/dev/null; then
    fail "child processes left running after shutdown"
fi
pass "shutdown left no child processes"
echo "[E2E] PASS"
