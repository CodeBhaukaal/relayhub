<div align="center">

<img src="docs/screenshots/dashboard-dark.png" alt="RelayHub dashboard" width="100%"/>

# ⚡ RelayHub

**Self-hosted, secure, real-time control for ESP32 relay boards — over your own MQTT broker.**

Drag-and-drop dashboard · per-device MQTT ACLs · device-confirmed state · encrypted remote Wi-Fi change · one-command Docker deploy

[![License: MIT](https://img.shields.io/badge/License-MIT-10b981.svg)](LICENSE)
![Go](https://img.shields.io/badge/Go-backend-00ADD8?logo=go&logoColor=white)
![React](https://img.shields.io/badge/React_18-TypeScript-61DAFB?logo=react&logoColor=black)
![Tailwind](https://img.shields.io/badge/Tailwind-v4-38BDF8?logo=tailwindcss&logoColor=white)
![ESP32](https://img.shields.io/badge/ESP32-WROOM--32-E7352C?logo=espressif&logoColor=white)
![EMQX](https://img.shields.io/badge/EMQX-5.x-6E44FF)
![Docker](https://img.shields.io/badge/Docker-ready-2496ED?logo=docker&logoColor=white)

[Features](#-features) · [Screenshots](#-screenshots) · [Quick start](#-quick-start) · [Firmware](#-esp32-firmware) · [Deploy](#-deploy-with-docker) · [Architecture](#-architecture) · [Security](#-security)

</div>

---

## ✨ Features

| | |
|---|---|
| 🎛️ **Dashboard builder** | Unlimited switch widgets, drag-and-drop ordering, rooms/groups, 19 icons, 8 accent colours, wide tiles, toggle or momentary (pulse) mode, auto-off timers |
| 🔁 **Remap without reflashing** | Any widget → any `(device, relay channel)`. Two widgets on one relay stay in sync (with a warning) |
| ✅ **Honest state** | UI shows what the ESP32 *reported*, not what was requested. Pending spinner, 8 s ack timeout → “state unknown”, offline devices are greyed out |
| 📡 **Works anywhere** | ESP32 makes an **outbound** MQTT/TLS connection — home broadband, phone hotspot, CGNAT. No port forwarding, no static IP |
| 🔐 **Per-device security** | Each board gets its own EMQX user + ACL limited to its own topics; default-deny broker policy |
| 📶 **Remote Wi-Fi change** | New credentials are sealed to *that* ESP32 (X25519 + HKDF + AES-GCM), tried as a candidate, committed only after the broker is reachable — otherwise **automatic rollback** |
| 🛟 **Local recovery** | Hold BOOT 5 s → unique-password setup AP with network scan; USB serial console as a fallback |
| 🧯 **Relay safety** | Pins forced OFF before networking, boot-strapping/flash/input-only GPIOs blocked (backend *and* firmware), per-channel power-on policy, command expiry + de-duplication |
| 🌗 **Polished UI** | Dark & light themes, mobile-first, keyboard accessible, live updates over SSE |
| 🐳 **One-command deploy** | Multi-stage Docker image (~24 MB, distroless, non-root), optional Caddy for automatic HTTPS, backup/restore scripts |

## 📸 Screenshots

<table>
<tr>
<td width="50%"><img src="docs/screenshots/overview.png" alt="Overview"/><p align="center"><b>Overview</b> — fleet health & live activity</p></td>
<td width="50%"><img src="docs/screenshots/edit-mode.png" alt="Edit mode"/><p align="center"><b>Edit mode</b> — drag, resize, duplicate, delete</p></td>
</tr>
<tr>
<td><img src="docs/screenshots/widget-editor.png" alt="Widget editor"/><p align="center"><b>Widget editor</b> — map to any device/channel</p></td>
<td><img src="docs/screenshots/device-detail.png" alt="Device detail"/><p align="center"><b>Device</b> — channels, GPIO, logic, power-on policy</p></td>
</tr>
<tr>
<td><img src="docs/screenshots/wifi-wizard.png" alt="Wi-Fi wizard"/><p align="center"><b>Encrypted Wi-Fi change</b> with rollback</p></td>
<td><img src="docs/screenshots/dashboard-light.png" alt="Light theme"/><p align="center"><b>Light theme</b></p></td>
</tr>
<tr>
<td><img src="docs/screenshots/devices.png" alt="Devices"/><p align="center"><b>Devices</b> — signal, firmware, status</p></td>
<td><img src="docs/screenshots/activity.png" alt="Activity"/><p align="center"><b>Activity log</b> — commands, acks, connectivity</p></td>
</tr>
</table>

<p align="center"><img src="docs/screenshots/mobile.png" alt="Mobile" width="300"/><br/><b>Mobile</b></p>

## 🏗 Architecture

```mermaid
flowchart LR
  B[Browser<br/>React dashboard] -- HTTPS + SSE --> S[Go backend<br/>REST · SQLite · auth]
  S -- MQTT/TLS 8883 --> E[(Your EMQX broker)]
  S -. management API .-> E
  D[ESP32<br/>relay firmware] -- MQTT/TLS 8883<br/>outbound only --> E
  D -- GPIO --> R[Relay board]
```

- The **browser never talks MQTT** — the backend owns the broker session and all secrets.
- The **ESP32 only dials out**, so it works behind any NAT, including mobile hotspots.
- EMQX stays **external**; RelayHub enrols devices through its management API.

```
backend/    Go API, MQTT gateway, EMQX enrolment, Wi-Fi sealing, migrations (serves the built UI)
frontend/   React + TypeScript + Tailwind v4 + dnd-kit
firmware/   Arduino-ESP32 (ESP-IDF 5) firmware for ESP32-WROOM-32
deploy/     Dockerfile, compose, Caddy, install / backup / restore scripts
infra/      emqx_setup.py (broker auth + ACL), broker CA
docs/       MQTT contract, security model, acceptance checklist, screenshots
```

## 🚀 Quick start

**Requirements:** an EMQX 5.x broker with a TLS listener (8883) and an API key, Go 1.27+, Node 20+, Python 3.

```bash
git clone https://github.com/CodeBhaukaal/relayhub.git && cd relayhub
cp .env.example .env          # fill in EMQX URL + API key, generate the secrets
python -I infra/emqx_setup.py # enables auth + default-deny ACL, creates the backend MQTT user
cd frontend && npm ci && npm run build && cd ..
cd backend && go build -o relayhub . && ./relayhub
```

Open **http://localhost:8090** and sign in with `ADMIN_USERNAME` / `ADMIN_INITIAL_PASSWORD`.

> ⚠️ `infra/emqx_setup.py` switches your broker to **authenticated + default-deny**. Existing anonymous clients will be disconnected.

## 🔌 ESP32 firmware

**Board:** ESP32-WROOM-32 (any "ESP32 Dev Module") · **Core:** esp32 3.3.x · **Library:** ArduinoJson 7

### Easiest: RelayHub Flasher (Windows EXE, no commands)

Download **`RelayHub-Flasher.exe`** from the [latest release](https://github.com/CodeBhaukaal/relayhub/releases/latest). It is a single file, so just double-click it.

| Tab | What it does |
|---|---|
| **ESP32 – Flash & Setup** | Detects the board on plug-in, flashes the bundled firmware, writes the hotspot name/password, the setup-page login, Wi-Fi and cloud credentials over USB, then checks that the board comes online. **Only the hotspot is required.** Leave Wi-Fi/cloud empty and fill them in later on the setup page. |
| **ESP32 – Tools** | Detect chip · save settings only · open hotspot now · reboot · factory reset · erase flash · backup firmware · install USB driver (CP210x / CH340 / CH9102 / FTDI) |
| **📱 Mobile App** | Turns your website URL into a signed Android APK (WebView). Install it on the phone with a QR code. |
| **Arduino Uno / Nano** | Uploads `.hex` sketches (STK500, 115200 / 57600) |
| **Serial monitor** | Live board console |

- 32 UI languages, including all 22 scheduled languages of India.
- Manuals: [हिंदी](tools/flasher/USER_MANUAL.md) · [English](tools/flasher/USER_MANUAL_EN.md) · [中文](tools/flasher/USER_MANUAL_ZH.md)
- Build it yourself: `powershell -ExecutionPolicy Bypass -File toolslasheruild_exe.ps1`. This installs Python packages, arduino-cli and the ESP32 core automatically, compiles the firmware, builds the APK template and the EXE, then runs a self-test. Use `-SkipApk` to skip the APK template.

### Setup page (hotspot / captive portal)

The hotspot opens in any of these cases:
- after **3 quick power ON/OFF cycles** (each ON for 2–3 s; leave it ON after the third),
- after **3 minutes without Wi-Fi**,
- when **BOOT is held for 5 s**,
- on first boot when Wi-Fi or cloud credentials are missing (stays open 30 min).

On the phone, join the hotspot. The setup page **opens by itself**; if not, open `http://192.168.4.1`. Then:

- **Login first.** The default is `admin` / `admin`. Set your own in the Flasher or on the page. After 5 wrong attempts the page locks for 1 minute. Factory reset restores `admin` / `admin`.
- **Status** shows Wi-Fi, IP address, signal, cloud connection, Device ID, MAC and firmware.
- Change or forget Wi-Fi · add, edit or clear the cloud credentials (Device ID, MQTT password, broker) · rename the hotspot and change its password · change the login · factory reset (type `RESET`).
- The page is English only and served gzipped (~4 KB) to keep the firmware small.

**Flasher troubleshooting**

| Message | Fix |
|---|---|
| *board did not answer after the flash* | The Flasher resets the board twice by itself. If it still fails, press **EN/RST** once, or re-plug USB, then run **Flash & Set up** again with *Flash firmware* unticked. |
| *Failed to connect* | Hold **BOOT**, tap **EN**, release BOOT, then retry |
| *port busy / Access denied* | Close Arduino IDE and other serial monitors |
| No COM port | Use a USB **data** cable, then **Tools → Install USB driver** |
| Wi-Fi fails | ESP32 supports **2.4 GHz only** |

### Manual build

```bash
cp firmware/relay_node/config.example.h firmware/relay_node/config.h   # set your broker host
arduino-cli lib install ArduinoJson@7.2.1
arduino-cli compile --fqbn esp32:esp32:esp32 firmware/relay_node
arduino-cli upload  --fqbn esp32:esp32:esp32 -p COM3 firmware/relay_node
```

**Onboard a board**

1. Dashboard → **Devices → Add device** → copy the Device ID + MQTT password (shown once).
2. Use the **RelayHub Flasher**, or: first boot → join Wi-Fi `RelayHub-XXXX` → open `http://192.168.4.1` → pick a **2.4 GHz** network, enter Wi-Fi + device credentials → Save.
   *Or over USB serial (115200):* `SET ssid …` · `SET pass …` · `SET dev …` · `SET mqttpass …` · `SET apssid …` · `SET appw …` · `REBOOT`
3. The board shows up **Online** — map widgets to its channels.

**Default wiring** (changeable per channel in the UI)

| Relay | IN1 | IN2 | IN3 | IN4 | IN5 | IN6 | IN7 | IN8 |
|---|---|---|---|---|---|---|---|---|
| GPIO | 16 | 17 | 18 | 19 | 21 | 22 | 23 | 25 |

Every pin can be assigned in the UI's board map as **relay/output**, **digital input** or **analog sensor** (ADC1: 32–39). Reserved: BOOT `0`, status LED `2`, UART `1 3`, flash `6–11`; strapping pins `5 12 15` are allowed with a warning; `34–39` are input-only.

**Wi-Fi recovery without USB:** the board opens its setup hotspot after 3 min without Wi-Fi, or when power is switched ON/OFF 3 times quickly (each ON < 8 s). Hold **BOOT 5 s** also works. See *Setup page* above.
Status LED (GPIO2): **solid** = cloud connected · **slow blink** = Wi-Fi only · **fast blink** = offline / setup.

Serial console commands: `SET`/`SETX` (keys `ssid pass dev mqttpass broker apssid appw webuser webpass`) · `INFO` (JSON) · `SCAN` · `STATUS` · `AP` · `SELFTEST` (crypto interop check) · `REBOOT` · `FACTORY`.

> ⚡ Test with low-voltage loads first. Mains wiring must use properly rated, isolated relay modules, fusing and an enclosure, installed by a qualified person.

## 🐳 Deploy with Docker

Everything needed is in [`deploy/`](deploy/):

```bash
bash scripts/package-deploy.sh   # copies current source into deploy/app
scp -r deploy user@server:~/relayhub
ssh user@server 'cd ~/relayhub && chmod +x *.sh && ./install.sh'          # http://server:8090
ssh user@server 'cd ~/relayhub && ./install.sh --https'                   # automatic Let's Encrypt
```

`install.sh` creates `.env`, generates secrets, asks for the missing EMQX credentials and starts the stack. Backups: `./backup.sh` · restore/import: `./restore.sh file.db`. Full guide → [deploy/README.md](deploy/README.md).

## 📡 MQTT contract

```
iot/v1/devices/{id}/commands/relay/{ch}   backend → device  (QoS1, never retained)
iot/v1/devices/{id}/commands/config       backend → device  (channels / sealed Wi-Fi)
iot/v1/devices/{id}/state/availability    device  → backend (retained, LWT)
iot/v1/devices/{id}/state/relay/{ch}      device  → backend (retained, ack + state)
iot/v1/devices/{id}/state/info            device  → backend (RSSI, uptime, heap)
iot/v1/devices/{id}/events | config/ack   device  → backend
```

Payloads, statuses and the Wi-Fi sealing scheme → [docs/MQTT_CONTRACT.md](docs/MQTT_CONTRACT.md).

## 🔐 Security

- Default-deny broker, one MQTT identity per device, management API never exposed to browsers
- bcrypt passwords, HttpOnly SameSite=Strict sessions, CSRF header, login rate-limit, strict CSP
- Wi-Fi passwords sealed end-to-end to a single device; never stored or logged server-side
- Commands carry IDs + expiry; duplicates and late commands are rejected by the firmware

Hardening checklist (real broker certificate, closing public ports, flash encryption) → [docs/SECURITY.md](docs/SECURITY.md).

## 🧪 Testing

```bash
cd backend && go test ./...     # crypto round-trip + device/expiry binding, GPIO allowlist
```

On the device: `SELFTEST` over serial decrypts a payload sealed by the Go backend. Manual acceptance checklist (broadband, hotspot, rollback, power-cycle) → [docs/TEST_CHECKLIST.md](docs/TEST_CHECKLIST.md).

## 🗺 Roadmap

- [ ] Signed OTA firmware updates
- [ ] TOTP two-factor login & multi-user roles
- [ ] Schedules and scenes
- [ ] Physical contact feedback input per channel
- [ ] PostgreSQL option

## 🤝 Contributing

Issues and PRs are welcome. Please run `go test ./...` and `npm run build` before opening a PR, and never commit `.env` or `config.h`.

## 📄 License

[MIT](LICENSE)

<div align="center"><sub>If RelayHub saved you time, consider giving it a ⭐</sub></div>

---

## 🖥 RelayHub Flasher – screenshot

![RelayHub Flasher – ESP32 Flash & Setup tab](docs/screenshots/flasher.png)

*ESP32 – Flash & Setup tab.* Fill in the **hotspot name and password** (required). The setup-page login defaults to `admin` / `admin`. Wi-Fi and cloud details are optional. Press **⚡ Flash & Set up**. Download it from the [latest release](https://github.com/CodeBhaukaal/relayhub/releases/latest).
