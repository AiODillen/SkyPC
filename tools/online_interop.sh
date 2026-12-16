#!/usr/bin/env bash
# Runs the interop test of the online client against the REAL server binary (server-rs/target/release/skypc-server).
# Builds nothing: build the server with `./dev server build --release` and the test target `online_interop` first.
#
#   tools/online_interop.sh <online_interop test binary>
#
# Exit 0 passed, 1 failed, 77 skipped (no server binary: ctest's SKIP_RETURN_CODE), 2 usage or setup error.
# SKYPC_SERVER_BIN overrides the server binary. The script makes a private temp folder (config, database, resume secret, client
# data, server log), picks two free loopback ports, and on EVERY way out (normal, failure, INT, TERM, HUP) stops the server it
# started (by its pid file, after checking that the process really runs this config) and removes the folder.
# The config below follows server-rs/deploy/config.toml; each value that differs from the default is explained.
set -u

if [ "$(uname -s)" != Linux ]; then
    echo "online_interop: SKIPPED: Linux only (the server is stopped by its /proc entry)"
    exit 77
fi

test_bin="${1:-}"
if [ -z "$test_bin" ] || [ ! -x "$test_bin" ]; then
    echo "usage: tools/online_interop.sh <online_interop test binary>" >&2
    exit 2
fi
root="$(cd "$(dirname "$0")/.." && pwd)"
server_bin="${SKYPC_SERVER_BIN:-$root/server-rs/target/release/skypc-server}"
if [ ! -x "$server_bin" ]; then
    echo "online_interop: SKIPPED: no server binary at $server_bin (build it: ./dev server build --release)"
    exit 77
fi

if [ -n "$(find "$root/server-rs/src" "$root/server-rs/Cargo.lock" -newer "$server_bin" -print -quit 2>/dev/null)" ]; then
    echo "online_interop: WARNING: $server_bin is older than the server sources (rebuild: ./dev server build --release)"
fi

tmp="$(mktemp -d "${TMPDIR:-/tmp}/skypc-interop.XXXXXX")" || exit 2
test_pid=""

stop_server() {
    local pid
    pid="$(cat "$tmp/server.pid" 2>/dev/null)" || return 0
    case "$pid" in '' | *[!0-9]*) return 0 ;; esac
    # only a process that really is the server we configured (a stale pid file must never name somebody else's process)
    if [ -r "/proc/$pid/cmdline" ] && tr '\0' ' ' <"/proc/$pid/cmdline" | grep -q -- "$tmp/config.toml"; then
        kill -TERM "$pid" 2>/dev/null
        for _ in $(seq 1 100); do
            kill -0 "$pid" 2>/dev/null || return 0
            sleep 0.1
        done
        kill -KILL "$pid" 2>/dev/null
    fi
}
cleanup() {
    trap '' INT TERM HUP
    if [ -n "$test_pid" ] && kill -0 "$test_pid" 2>/dev/null; then
        kill -TERM "$test_pid" 2>/dev/null
        wait "$test_pid" 2>/dev/null
    fi
    stop_server
    rm -rf "$tmp"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM HUP

ports="$("$test_bin" --free-ports)" || { echo "online_interop: no free loopback ports" >&2; exit 2; }
read -r http_port relay_port <<<"$ports"
if [ -z "${http_port:-}" ] || [ -z "${relay_port:-}" ]; then
    echo "online_interop: no free loopback ports" >&2
    exit 2
fi

# - allow_shared_client_address: no reverse proxy header here, every client is 127.0.0.1 (the server refuses to start otherwise)
# - pow_*: registration proof of work of 4 bits (the default asks for 16 to 28)
# - new_key_wait_s = 0: a new key may send friend requests and publish publicly at once (the default waits 30 minutes)
# - min_build = 0: every build is served (no 426); the client still sends X-Skypc-Build
# - clock_skew_s = 5: the warm-up after a start lasts one skew (about 5 s instead of 60 s); the test's +90 s clock is still far outside
# - drain_s = 4: the test's DRAIN assertion expects exactly this number
# - relay_*: raised so that 1000 messages each way in a burst are not dropped on a fast loopback (the defaults budget a real game)
cat >"$tmp/config.toml" <<TOML
store_path = "$tmp/skypc.db"
resume_secret_path = "$tmp/resume.key"
audience = "interop.test"
http_bind = "127.0.0.1:$http_port"
relay_bind = "127.0.0.1:$relay_port"
relay_enabled = true
allow_shared_client_address = true
min_build = 0
new_key_wait_s = 0
pow_base_difficulty = 4
pow_max_difficulty = 8
clock_skew_s = 5
drain_s = 4
relay_room_bytes_per_s = 8000000
relay_room_bucket_bytes = 16000000
relay_room_burst_bytes = 16000000
relay_conn_pkts_per_s = 100000
relay_conn_pkts_burst = 100000
relay_conn_bytes_per_s = 8000000
relay_conn_bytes_burst = 16000000
TOML

"$test_bin" "$server_bin" "$tmp/config.toml" "$tmp" "$http_port" "$relay_port" &
test_pid=$!
wait "$test_pid"
rc=$?
test_pid=""
exit "$rc"
