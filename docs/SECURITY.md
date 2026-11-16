# Security model

## What RelayHub does
- **Broker auth:** password auth (EMQX built-in DB, salted SHA-256) + built-in authorization with `no_match = deny`. The default `file` ACL (ends with `{allow, all}`) is disabled. `infra/emqx_setup.py` applies this idempotently.
- **Per-device isolation:** one MQTT user per device, ACL limited to `iot/v1/devices/{id}/…`; the backend user is limited to `iot/v1/#`.
- **Credentials shown once:** device MQTT passwords are displayed once at creation and never stored by RelayHub (EMQX keeps the hash). Rotate from the device page.
- **Web:** bcrypt passwords, HttpOnly + SameSite=Strict session cookie (HMAC-hashed in DB), CSRF header on mutations, login rate limit, strict CSP, no broker or API secrets in the browser bundle.
- **Wi-Fi changes:** passwords are sealed per device (X25519 → HKDF-SHA256 → AES-256-GCM, AAD binds device/op/expiry), never written to DB or logs.
- **Relay safety:** pins are written to the OFF level before `pinMode(OUTPUT)`; strapping/flash/input-only pins rejected in backend **and** firmware; commands expire; command topics are never retained.

## Hardening checklist for your deployment
1. **Use a real TLS certificate on the broker.** EMQX ships a demo certificate (`CN=Server`, issuer "EMQ RootCA") whose private key is public. Install a certificate for your broker hostname (e.g. Let's Encrypt), then
   - backend: leave `MQTT_CA_FILE` empty (system roots) and set `MQTT_TLS_INSECURE_SKIP_HOSTNAME=false`
   - firmware: put ISRG Root X1 in `broker_ca.h`, set `SKIP_CERT_CN_CHECK 0` in `config.h`, reflash once.
2. **Don't expose the EMQX dashboard (18083) or plain MQTT (1883 / WS 8083) to the internet.** Devices and backend only need 8883.
3. Rotate EMQX API keys and the admin password after setup; keep `.env` at `chmod 600`.
4. Consider ESP32 flash encryption / NVS encryption / secure boot for devices in untrusted places (eFuse burning is irreversible, so plan it).
5. Run the web UI behind HTTPS (`--https` profile or your own reverse proxy) and set `SECURE_COOKIES=true`.

Found a vulnerability? Please open a private security advisory on GitHub rather than a public issue.
