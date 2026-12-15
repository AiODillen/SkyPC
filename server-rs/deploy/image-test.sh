#!/usr/bin/env bash
# Build the image and check it: read-only root, health route, one signed request, admin CLI inside,
# SIGTERM exits 0 within 35 s. Run on the host (needs podman); the signed request runs through
# `./dev server image-test` (cargo test --test image -- --ignored in the dev container, host network).
# Usage: server-rs/deploy/image-test.sh [path-to-./dev]
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
dev="${1:-$here/../../../../dev}"
name=skypc-server-imagetest
vol=skypc-server-imagetest-data
cd "$here/.."
podman build -t skypc-server --build-context repo="$here/../.." -f "$here/../Containerfile" "$here/.."
podman rm -f "$name" >/dev/null 2>&1 || true
podman volume rm -f "$vol" >/dev/null 2>&1 || true
# The shipped container config refuses to start until the client-address choice is made (RUNBOOK
# section 5); this test reaches the container directly, so it allows a shared client address.
conf=$(mktemp)
cp "$here/config.container.toml" "$conf"
echo 'allow_shared_client_address = true' >> "$conf"
chmod 0644 "$conf"
podman run -d --name "$name" --read-only --tmpfs /tmp --stop-timeout 30 --cap-drop=all --security-opt no-new-privileges \
    --memory 512m --pids-limit 256 -v "$vol:/data" \
    -v "$conf:/etc/skypc/config.toml:ro" \
    -p 127.0.0.1:18080:8080 -p 127.0.0.1:17777:7777/udp skypc-server
trap 'podman rm -f "$name" >/dev/null 2>&1 || true; podman volume rm -f "$vol" >/dev/null 2>&1 || true; rm -f "$conf"' EXIT
# The shipped container config alone must refuse to start (explicit client-address choice).
if refusal=$(timeout 20 podman run --rm --read-only -v "$here/config.container.toml:/etc/skypc/config.toml:ro" -v "$vol:/data" skypc-server 2>&1 >/dev/null); then
    echo "FAIL: the shipped container config started without a client-address choice"; exit 1
fi
case "$refusal" in
    *"trusted_client_header is not set"*) ;;
    *) echo "FAIL: it refused to start, but not for the client-address choice (or timed out): $refusal"; exit 1 ;;
esac
for _ in $(seq 1 30); do curl -fsS http://127.0.0.1:18080/healthz >/dev/null 2>&1 && break; sleep 1; done
curl -fsS http://127.0.0.1:18080/healthz
"$dev" server test --test image -- --ignored --nocapture
podman exec "$name" /skypc-server --config /etc/skypc/config.toml admin purge-expired
# the documented command (RUNBOOK section 10): the directory does not exist yet and is made by the tool
podman exec "$name" /skypc-server --config /etc/skypc/config.toml admin backup /data/backups/skypc-test.db
out=$(mktemp -u)
podman cp "$name:/data/backups/skypc-test.db" "$out"
[ -s "$out" ] || { echo "FAIL: backup copy missing or empty"; exit 1; }
echo 'backup copied out'
rm -f "$out"
start=$(date +%s)
podman stop -t 35 "$name" >/dev/null
code=$(podman inspect -f '{{.State.ExitCode}}' "$name")
took=$(( $(date +%s) - start ))
echo "exit code $code after ${took}s"
if [ "$code" != 0 ] || [ "$took" -ge 35 ]; then echo "FAIL: SIGTERM exit"; exit 1; fi

# Informational (not an assertion): which source address does a container see for a connection made
# from this host, with this runtime? It decides what `trusted_proxy_source` must be (RUNBOOK section 5).
# Needs the python:3.12-slim image to be present locally; skipped otherwise. Connections from another
# machine cannot be made from here: whether a remote client's address survives is NOT verified by this test.
if podman image exists docker.io/library/python:3.12-slim; then
    podman rm -f skypc-peerprobe >/dev/null 2>&1 || true
    podman run -d --rm --name skypc-peerprobe -p 127.0.0.1:18081:8081 docker.io/library/python:3.12-slim python3 -c "
import socket
t=socket.socket();t.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1);t.bind(('0.0.0.0',8081));t.listen()
while 1:
    c,a=t.accept();print('peer',a[0],flush=True);c.close()" >/dev/null
    sleep 2
    python3 -c "import socket; socket.create_connection(('127.0.0.1',18081)).close()" || true
    sleep 1
    echo "source address seen inside the container for a loopback connection from the host: $(podman logs skypc-peerprobe 2>&1 | tail -1)"
    podman kill skypc-peerprobe >/dev/null 2>&1 || true
fi
