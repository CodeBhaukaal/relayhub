#!/usr/bin/env bash
# Restore (or import your existing local DB):  ./restore.sh path/to/relayhub.db
set -euo pipefail
cd "$(dirname "$0")"; [ -f "${1:-}" ] || { echo "usage: $0 file.db"; exit 1; }
docker compose stop relayhub
vol="$(docker volume ls -q | grep relayhub-data | head -1)"
docker run --rm -v "$vol":/data -v "$(cd "$(dirname "$1")" && pwd)":/in alpine \
  sh -c "rm -f /data/relayhub.db-wal /data/relayhub.db-shm && cp /in/$(basename "$1") /data/relayhub.db && chown 65532:65532 /data/relayhub.db"
docker compose start relayhub && echo "Restored."
