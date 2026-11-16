#!/usr/bin/env bash
# Refresh deploy/app with the current backend + frontend source (no secrets, no builds).
set -euo pipefail
cd "$(dirname "$0")/.."
rm -rf deploy/app && mkdir -p deploy/app
tar --exclude='*.exe' --exclude='web/dist/*' -cf - backend | tar -xf - -C deploy/app
mkdir -p deploy/app/backend/web/dist && echo '<!doctype html>' > deploy/app/backend/web/dist/index.html
tar --exclude='node_modules' --exclude='dist' -cf - frontend | tar -xf - -C deploy/app
cp infra/emqx-ca.pem deploy/emqx-ca.pem
echo "deploy/app refreshed"
