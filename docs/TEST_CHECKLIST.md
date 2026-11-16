# Acceptance checklist

Status legend: ✅ verified in this setup · ⏳ needs the board on Wi-Fi / physical test

| # | Check | Status |
|---|---|---|
| 1 | Backend connects to EMQX 8883 with its own credentials (anonymous now rejected) | ✅ |
| 2 | `go test ./...` – Wi-Fi sealing round-trip, device/expiry binding, GPIO allowlist | ✅ |
| 3 | Firmware compiles; `SELFTEST` decrypts a Go-sealed payload on the real ESP32 | ✅ |
| 4 | Device enrolment creates EMQX user + ACL; credentials stored in device NVS | ✅ |
| 5 | Relays stay OFF through boot (watch LEDs on relay board while pressing EN) | ⏳ |
| 6 | Device online in dashboard after portal provisioning on home Wi-Fi | ⏳ |
| 7 | Toggle: spinner → device-reported state; unplug ESP32 mid-command → "No ack – state unknown" | ⏳ |
| 8 | Two widgets mapped to one channel stay in sync | ⏳ |
| 9 | Phone hotspot (2.4 GHz): device online remotely; turn hotspot off → offline within ~2.5 min; on → returns automatically | ⏳ |
| 10 | Remote Wi-Fi change to valid network → `connected`; to wrong password → `rolled_back` | ⏳ |
| 11 | Rollback failure → RelayHub-XXXX AP appears for 10 min | ⏳ |
| 12 | Hold BOOT 5 s → setup AP; reprovision works | ⏳ |
| 13 | Channel GPIO remap acknowledged by device; unsafe pin rejected by UI/API/firmware | ⏳ |
| 14 | Restart backend → states restored from retained topics; restart EMQX → both reconnect | ⏳ |
| 15 | `grep` frontend bundle for MQTT/API secrets → none | ✅ (UI only calls /api) |
