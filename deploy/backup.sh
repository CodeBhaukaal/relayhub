#!/usr/bin/env bash
# Hot backup of the RelayHub database to ./backups/relayhub-YYYYmmdd-HHMMSS.db
set -euo pipefail
cd "$(dirname "$0")"; mkdir -p backups
f="backups/relayhub-$(date +%Y%m%d-%H%M%S).db"
docker run --rm -v "$(docker volume ls -q | grep relayhub-data | head -1)":/data -v "$PWD/backups":/b alpine \
  sh -c "apk add -q sqlite >/dev/null && sqlite3 /data/relayhub.db \".backup /b/$(basename "$f")\""
echo "Saved $f"
