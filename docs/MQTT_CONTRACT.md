# MQTT topic contract (v1)

Prefix: `iot/v1/devices/{deviceId}/`. Each device's MQTT username = `deviceId`; its ACL (EMQX built-in DB, `no_match = deny`) is:

| Topic | Device may | Backend may |
|---|---|---|
| `commands/relay/{ch}` | subscribe | publish (QoS1, **not retained**) |
| `commands/config` | subscribe | publish (QoS1, not retained) |
| `state/availability` | publish (retained; LWT `{"online":false}`) | subscribe |
| `state/relay/{ch}` | publish (retained) | subscribe |
| `state/info` | publish (retained, every 60 s) | subscribe |
| `events` | publish | subscribe |
| `config/ack` | publish | subscribe |

## Relay command → ack
```json
// commands/relay/3
{"commandId":"uuid","requestedState":"ON","issuedAt":"2026-11-16T13:30:00Z","expiresAt":"2026-11-16T13:30:10Z","autoOffSec":0}
// state/relay/3
{"commandId":"uuid","channelId":3,"reportedState":"ON","status":"applied","timestamp":"2026-11-16T13:30:01Z"}
```
`status`: `applied | duplicate | expired | rejected | boot | config | auto_off`. Device rejects commands when its NTP clock is not synced or `expiresAt` passed (+2 s skew). Last 24 command IDs are de-duplicated. Backend waits 8 s for the ack, otherwise reports `timeout` (state **unknown**, never assumed).

## Birth message (`state/availability`, retained)
```json
{"online":true,"fw":"1.0.0","pubkey":"<X25519 base64>","ssid":"...","ip":"...","rssi":-61,
 "channels":[{"id":1,"kind":"relay","gpio":16,"activeLow":true}]}
```

## Config
```json
// channels (hardware map) – device validates allowlist/duplicates, all relays OFF, then applies
{"type":"channels","opId":"uuid","expiresAt":1763300000,"channels":[{"id":1,"kind":"relay","gpio":16,"activeLow":true,"policy":"off"}]}
// wifi – sealed to the device's X25519 key
{"type":"wifi","opId":"uuid","expiresAt":1763300000,"sealed":{"epk":"b64","nonce":"b64","ct":"b64"}}
// config/ack
{"opId":"uuid","kind":"wifi","stage":"received|switching|connected|rolled_back|failed","detail":""}
```
Wi-Fi sealing: `shared = X25519(eph, devicePub)`, `key = HKDF-SHA256(shared, salt=opId, info="relayhub-wifi-v1")`, AES-256-GCM, AAD = `deviceId|opId|expiresAt`. Verified on hardware with the firmware `SELFTEST` serial command.

Channel kinds (pin rules: `backend/gpio.go`, mirrored in firmware `pinOk`):
- `relay` – on/off output; accepts `commands/relay/{ch}`.
- `input` – digital input; device publishes `state/relay/{ch}` with `reportedState` `ON`/`OFF` and `status:"input"` on every debounced change. Commands are rejected.
- `analog` – ADC1 pins 32–39; `reportedState` is the raw reading `"0".."4095"`, `status:"sensor"`, every 2 s when it moves more than ~1 %, and at least once a minute.
On birth the backend compares the reported pin map with the one saved in the web UI and pushes its own if they differ.
