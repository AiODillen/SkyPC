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
podman run -d --name "$name" --read-only --cap-drop=all --security-opt no-new-privileges \
    --memory 512m --pids-limit 256 -v "$vol:/data" \
    -v "$here/config.container.toml:/etc/skypc/config.toml:ro" \
    -p 127.0.0.1:18080:8080 -p 127.0.0.1:17777:7777/udp skypc-server
trap 'podman rm -f "$name" >/dev/null 2>&1 || true; podman volume rm -f "$vol" >/dev/null 2>&1 || true' EXIT
for _ in $(seq 1 30); do curl -fsS http://127.0.0.1:18080/healthz >/dev/null 2>&1 && break; sleep 1; done
curl -fsS http://127.0.0.1:18080/healthz
"$dev" server test --test image -- --ignored --nocapture
podman exec "$name" /skypc-server --config /etc/skypc/config.toml admin purge-expired
podman exec "$name" /skypc-server --config /etc/skypc/config.toml admin backup /data/backup.db
start=$(date +%s)
podman stop -t 35 "$name" >/dev/null
code=$(podman inspect -f '{{.State.ExitCode}}' "$name")
took=$(( $(date +%s) - start ))
echo "exit code $code after ${took}s"
[ "$code" = 0 ] && [ "$took" -lt 35 ]
