#!/usr/bin/env bash
# RelayHub one-shot installer (Linux server with Docker).
#   ./install.sh            -> HTTP on port 8090
#   ./install.sh --https    -> HTTPS via Caddy on $RELAYHUB_DOMAIN
set -euo pipefail
cd "$(dirname "$0")"
command -v docker >/dev/null || { echo "Docker not found. Install: curl -fsSL https://get.docker.com | sh"; exit 1; }
docker compose version >/dev/null || { echo "Docker Compose v2 plugin missing."; exit 1; }

[ -f .env ] || { cp .env.example .env; chmod 600 .env; echo "Created .env"; }
gen() { head -c 48 /dev/urandom | base64 | tr -dc 'A-Za-z0-9' | head -c "$1"; }
setv() { grep -q "^$1=" .env && sed -i "s|^$1=.*|$1=$2|" .env || echo "$1=$2" >> .env; }
getv() { grep -E "^$1=" .env | cut -d= -f2- || true; }

[ -n "$(getv SESSION_SECRET)" ] || setv SESSION_SECRET "$(gen 64)"
if [ -z "$(getv ADMIN_INITIAL_PASSWORD)" ]; then p="$(gen 16)"; setv ADMIN_INITIAL_PASSWORD "$p"; echo "Generated admin password: $p  (change it after login)"; fi
for k in EMQX_API_KEY EMQX_API_SECRET MQTT_PASSWORD; do
  if [ -z "$(getv $k)" ]; then read -rsp "$k: " v; echo; setv "$k" "$v"; fi
done

if [ "${1:-}" = "--https" ]; then
  [ -n "$(getv RELAYHUB_DOMAIN)" ] || { read -rp "Domain (DNS must point here): " d; setv RELAYHUB_DOMAIN "$d"; }
  setv SECURE_COOKIES true
  docker compose --profile https up -d --build
  echo "RelayHub: https://$(getv RELAYHUB_DOMAIN)"
else
  docker compose up -d --build
  echo "RelayHub: http://$(hostname -I 2>/dev/null | awk '{print $1}'):$(getv RELAYHUB_PORT)"
fi
docker compose ps
