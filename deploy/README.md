# RelayHub – Docker deployment

This folder is self-contained. Copy the whole `deploy/` folder to the server and run one command.
EMQX is **not** part of this stack; RelayHub connects to your existing broker (`mqtt.example.com:8883`).

```
deploy/
├── app/                 backend (Go) + frontend (React) source – built inside Docker
├── Dockerfile           multi-stage: node → go → distroless (~24 MB image, non-root)
├── docker-compose.yml   relayhub (+ optional caddy for HTTPS)
├── Caddyfile            automatic Let's Encrypt HTTPS
├── .env.example         all settings (no secrets)
├── emqx-ca.pem          broker CA (public)
├── install.sh / install.ps1   one-shot install
└── backup.sh / restore.sh     database backup / restore / import
```

## 1. Requirements
- Docker + Docker Compose v2 (`curl -fsSL https://get.docker.com | sh` on Ubuntu/Debian)
- Outbound access from the server to `mqtt.example.com:8883` and `:18083`
- For HTTPS: a domain (e.g. `relay.example.com`) whose DNS A-record points to the server, ports 80 + 443 open

## 2. Copy to the server
```bash
scp -r deploy user@SERVER:~/relayhub
ssh user@SERVER
cd ~/relayhub
```

## 3. Configure
```bash
cp .env.example .env && chmod 600 .env
nano .env
```
Fill `EMQX_API_KEY`, `EMQX_API_SECRET`, `MQTT_PASSWORD` (same values as your dev `.env`), plus `ADMIN_INITIAL_PASSWORD` (min 10 chars) and `SESSION_SECRET` (`openssl rand -hex 32`).
`install.sh` generates the last two and asks for anything that's missing, so you can skip this step.

## 4. Install / start
```bash
./install.sh            # HTTP  → http://SERVER:8090
./install.sh --https    # HTTPS → https://RELAYHUB_DOMAIN  (Caddy + Let's Encrypt)
```
Windows/Docker Desktop: `.\install.ps1` or `.\install.ps1 -Https`.

Manual equivalent: `docker compose up -d --build` (add `--profile https` for Caddy).

## 5. Move your current data (devices, switches, admin user)
If you already ran RelayHub locally, stop it and import its database:
```bash
scp data/relayhub.db user@SERVER:~/relayhub/
./restore.sh relayhub.db
```
Keep the **same `SESSION_SECRET`** and `MQTT_*` values as the local `.env`. If the secret changes, users only need to log in again.
Run only **one** backend at a time (local or Docker). Two backends will both work, but they'll keep separate logs.

## Daily operations
| Task | Command |
|---|---|
| Logs | `docker compose logs -f relayhub` |
| Status / health | `docker compose ps` |
| Restart | `docker compose restart relayhub` |
| Stop | `docker compose down` (data kept in volume) |
| Backup DB | `./backup.sh` → `backups/` (cron: `0 3 * * * cd ~/relayhub && ./backup.sh`) |
| Restore | `./restore.sh backups/relayhub-XXXX.db` |
| Update after code changes | on the dev PC: `bash scripts/package-deploy.sh`, copy `deploy/app` again, then `docker compose up -d --build` |
| Rollback | `./restore.sh <backup>` + redeploy previous `app/` folder |

## Notes
- The ESP32 doesn't depend on this server. It talks only to EMQX, so redeploying RelayHub never needs a reflash.
- Expose only 80/443 (HTTPS profile) or 8090 behind your firewall/VPN. Never expose EMQX 18083 publicly.
- See `../docs/SECURITY.md`: the broker currently uses EMQX's demo TLS cert.
