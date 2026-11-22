// RelayHub ESP32 node firmware (relays, digital inputs, analog sensors)
// Target: ESP32-WROOM-32 (Arduino-ESP32 core 3.x, built on ESP-IDF 5)
// - Relays initialised to safe level BEFORE networking
// - MQTT over TLS (pinned CA) with LWT / birth / heartbeat
// - Command expiry + de-duplication, device-reported state only
// - Remote Wi-Fi change: X25519+HKDF+AES-GCM sealed payload, candidate + rollback
// - Local recovery portal (hotspot "RelayHub-XXXX"), opens on any of:
//     * power ON/OFF 3 times quickly (each ON shorter than ~8 s)
//     * Wi-Fi offline for OFFLINE_PORTAL_MIN minutes (router down / password changed)
//     * hold BOOT (GPIO0) 5 s, first boot / no config, serial "AP"
// - Serial console provisioning (SET/SETX/INFO/STATUS/REBOOT/AP/FACTORY), used by the RelayHub Flasher
// No secrets are compiled in. All credentials live in NVS.

#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <esp_task_wdt.h>
#include <esp_random.h>
#include <time.h>
#include "mqtt_client.h"
#include "secure_box.h"
// portal_html.h is the page source; only its gzip (portal_i18n.h) is compiled in
#include "portal_i18n.h"
#include "broker_ca.h"

#define FW_VERSION "1.3.0"
#define BOOT_BTN 0
#define STATUS_LED 2          // on-board LED (output only, after boot)
#define MAX_CH 24          // must match maxChannels in backend/api.go
#if __has_include("config.h")
#include "config.h"
#else
#include "config.example.h"
#endif
#ifndef AP_PASSWORD
#define AP_PASSWORD ""            // empty = random per-device password (shown on serial STATUS)
#endif
#ifndef OFFLINE_PORTAL_MIN
#define OFFLINE_PORTAL_MIN 3      // open hotspot after this many minutes without Wi-Fi
#endif
#define PORTAL_WINDOW_MIN 5       // hotspot stays this long (extended while a phone is connected)
#define RESET_TAPS 3              // quick power cycles that force the hotspot
#define TAP_WINDOW_MS 8000        // a boot counts as a "tap" if power is cut before this

// ---------------- configuration ----------------
// kind: 0=relay/on-off output, 1=digital input, 2=analog input (ADC1)
// policy (relay only): 0=off 1=on 2=restore
// activeLow: relay -> energised when pin LOW; input -> "ON" when pin reads LOW
enum { K_RELAY = 0, K_INPUT = 1, K_ANALOG = 2 };
struct ChannelCfg { uint8_t id; uint8_t gpio; bool activeLow; uint8_t policy; uint8_t kind; };
struct Cfg {
  String ssid, pass;            // active (last known good) network
  String deviceId, mqttPass, broker;
  ChannelCfg ch[MAX_CH]; uint8_t nch = 0;
} cfg;

// Mirrors backend/gpio.go. 0=BOOT button, 2=status LED, 1/3=USB serial, 6-11=flash are never used.
static const uint8_t OUT_GPIO[] = {4, 5, 12, 13, 14, 15, 16, 17, 18, 19, 21, 22, 23, 25, 26, 27, 32, 33};
static const uint8_t IN_ONLY_GPIO[] = {34, 35, 36, 39};   // input only, no internal pull-up
static const uint8_t ADC1_GPIO[] = {32, 33, 34, 35, 36, 39}; // ADC2 is unusable while Wi-Fi is on
static const uint8_t DEFAULT_PINS[] = {16, 17, 18, 19, 21, 22, 23, 25};

Preferences nvs;
bool relayOn[MAX_CH];         // relay: energised; input: active
uint32_t autoOffAt[MAX_CH];   // millis deadline, 0 = none
int analogVal[MAX_CH];        // last published ADC value (-1 = none yet)
uint32_t inChangedAt[MAX_CH]; // input debounce

template <size_t N> bool inList(const uint8_t (&l)[N], int g) { for (auto p : l) if (p == g) return true; return false; }
bool pinOk(int g, int kind) {
  if (kind == K_RELAY) return inList(OUT_GPIO, g);
  if (kind == K_INPUT) return inList(OUT_GPIO, g) || inList(IN_ONLY_GPIO, g);
  if (kind == K_ANALOG) return inList(ADC1_GPIO, g);
  return false;
}
const char* kindName(uint8_t k) { return k == K_INPUT ? "input" : k == K_ANALOG ? "analog" : "relay"; }

void loadConfig() {
  nvs.begin("rh", true);
  cfg.ssid = nvs.getString("ssid", ""); cfg.pass = nvs.getString("pass", "");
  cfg.deviceId = nvs.getString("dev", ""); cfg.mqttPass = nvs.getString("mpass", "");
  cfg.broker = nvs.getString("broker", DEFAULT_BROKER);
  String chj = nvs.getString("chs", "");
  uint32_t saved = nvs.getUInt("rstate", 0);
  nvs.end();
  cfg.nch = 0;
  JsonDocument d;
  if (chj.length() && !deserializeJson(d, chj)) {
    for (JsonObject o : d.as<JsonArray>()) {
      if (cfg.nch >= MAX_CH) break;
      int g = o["g"] | -1, k = o["k"] | 0;
      if (!pinOk(g, k)) continue;
      cfg.ch[cfg.nch++] = {(uint8_t)(o["i"] | 0), (uint8_t)g, (bool)(o["l"] | true), (uint8_t)(o["p"] | 0), (uint8_t)k};
    }
  }
  if (cfg.nch == 0) {
    for (uint8_t i = 0; i < sizeof(DEFAULT_PINS); i++) cfg.ch[cfg.nch++] = {(uint8_t)(i + 1), DEFAULT_PINS[i], true, 0, K_RELAY};
  }
  for (int i = 0; i < cfg.nch; i++) {
    uint8_t p = cfg.ch[i].policy;
    relayOn[i] = cfg.ch[i].kind == K_RELAY && ((p == 1) ? true : (p == 2) ? ((saved >> i) & 1) : false);
    autoOffAt[i] = 0; analogVal[i] = -1; inChangedAt[i] = 0;
  }
}

void saveChannels() {
  JsonDocument d; JsonArray a = d.to<JsonArray>();
  for (int i = 0; i < cfg.nch; i++) { JsonObject o = a.add<JsonObject>(); o["i"] = cfg.ch[i].id; o["g"] = cfg.ch[i].gpio; o["l"] = cfg.ch[i].activeLow; o["p"] = cfg.ch[i].policy; o["k"] = cfg.ch[i].kind; }
  String s; serializeJson(d, s);
  nvs.begin("rh", false); nvs.putString("chs", s); nvs.end();
}

void saveRelayStates() {
  uint32_t m = 0; for (int i = 0; i < cfg.nch; i++) if (cfg.ch[i].kind == K_RELAY && relayOn[i]) m |= (1u << i);
  nvs.begin("rh", false);
  if (nvs.getUInt("rstate", 0xFFFFFFFF) != m) nvs.putUInt("rstate", m); // avoid flash wear
  nvs.end();
}

// ---------------- relays ----------------
inline void driveRelay(int i) {
  if (cfg.ch[i].kind != K_RELAY) return;
  bool level = relayOn[i] ? !cfg.ch[i].activeLow : cfg.ch[i].activeLow;
  digitalWrite(cfg.ch[i].gpio, level ? HIGH : LOW);
}

bool readInput(int i) { return (digitalRead(cfg.ch[i].gpio) == LOW) == cfg.ch[i].activeLow; }

void initRelays() {
  // Write the level first, then switch to output, so active-low boards never glitch ON.
  for (int i = 0; i < cfg.nch; i++) {
    uint8_t g = cfg.ch[i].gpio;
    if (cfg.ch[i].kind == K_RELAY) { driveRelay(i); pinMode(g, OUTPUT); driveRelay(i); }
    else if (cfg.ch[i].kind == K_INPUT) { pinMode(g, inList(IN_ONLY_GPIO, g) ? INPUT : INPUT_PULLUP); relayOn[i] = readInput(i); }
    else { pinMode(g, INPUT); analogSetPinAttenuation(g, ADC_11db); }
  }
}

int chIndex(int id) { for (int i = 0; i < cfg.nch; i++) if (cfg.ch[i].id == id) return i; return -1; }

// ---------------- device identity (X25519) ----------------
uint8_t devPriv[32], devPub[32];
String devPubB64;

void loadOrCreateKey() {
  nvs.begin("rh", false);
  if (nvs.getBytes("xpriv", devPriv, 32) != 32) {
    esp_fill_random(devPriv, 32);
    nvs.putBytes("xpriv", devPriv, 32);
  }
  nvs.end();
  sb_x25519_public(devPriv, devPub);
  devPubB64 = sb_b64encode(devPub, 32);
}

// ---------------- AP password (unique per device) ----------------
// Hotspot password: chosen in the Flasher (NVS "appw", 8-63 chars) > AP_PASSWORD in config.h > random
String apPassword() {
  nvs.begin("rh", false);
  String p = nvs.getString("appw", "");
  if (p.length() >= 8) { nvs.end(); return p; }
  if (strlen(AP_PASSWORD) >= 8) { nvs.end(); return AP_PASSWORD; }
  {
    const char* al = "abcdefghjkmnpqrstuvwxyz23456789";
    p = ""; for (int i = 0; i < 10; i++) p += al[esp_random() % 31];
    nvs.putString("appw", p);
  }
  nvs.end();
  return p;
}

// Hotspot name: chosen in the Flasher (NVS "apssid") or RelayHub-XXXX from the MAC
String apSsid() {
  nvs.begin("rh", true); String n = nvs.getString("apssid", ""); nvs.end();
  if (n.length()) return n;
  uint8_t m[6]; WiFi.macAddress(m); char b[24]; snprintf(b, sizeof b, "RelayHub-%02X%02X", m[4], m[5]); return b;
}

String chipJson() {
  JsonDocument d;
  d["chip"] = ESP.getChipModel(); d["rev"] = ESP.getChipRevision(); d["cores"] = ESP.getChipCores();
  d["flashMB"] = ESP.getFlashChipSize() / (1024 * 1024); d["psram"] = ESP.getPsramSize() > 0;
  d["mac"] = WiFi.macAddress(); d["sdk"] = ESP.getSdkVersion();
  String s; serializeJson(d, s); return s;
}

// ---------------- MQTT ----------------
esp_mqtt_client_handle_t mq = nullptr;
volatile bool mqttUp = false;
String topicBase;
struct InMsg { char topic[128]; char data[1024]; uint16_t len; };
QueueHandle_t inQ;

void mqttPublish(const String& sub, const String& payload, bool retain, int qos = 1) {
  if (!mq) return;
  esp_mqtt_client_publish(mq, (topicBase + sub).c_str(), payload.c_str(), payload.length(), qos, retain);
}

String isoNow() { time_t t = time(nullptr); struct tm tm; gmtime_r(&t, &tm); char b[24]; strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%SZ", &tm); return b; }
bool timeValid() { return time(nullptr) > 1700000000; }

void publishBirth() {
  JsonDocument d;
  d["online"] = true; d["fw"] = FW_VERSION; d["pubkey"] = devPubB64; d["model"] = String(ESP.getChipModel());
  d["ssid"] = WiFi.SSID(); d["ip"] = WiFi.localIP().toString(); d["rssi"] = WiFi.RSSI();
  JsonArray a = d["channels"].to<JsonArray>();
  for (int i = 0; i < cfg.nch; i++) { JsonObject o = a.add<JsonObject>(); o["id"] = cfg.ch[i].id; o["gpio"] = cfg.ch[i].gpio; o["activeLow"] = cfg.ch[i].activeLow; o["kind"] = kindName(cfg.ch[i].kind); }
  String s; serializeJson(d, s);
  mqttPublish("state/availability", s, true);
}

void publishRelay(int i, const char* cmdId, const char* status, const char* detail = nullptr) {
  JsonDocument d;
  if (cmdId && *cmdId) d["commandId"] = cmdId;
  d["channelId"] = cfg.ch[i].id;
  if (cfg.ch[i].kind == K_ANALOG) d["reportedState"] = String(analogVal[i] < 0 ? 0 : analogVal[i]);
  else d["reportedState"] = relayOn[i] ? "ON" : "OFF";
  d["status"] = status;
  if (detail) d["detail"] = detail;
  d["timestamp"] = isoNow();
  String s; serializeJson(d, s);
  mqttPublish("state/relay/" + String(cfg.ch[i].id), s, true);
}

void publishInfo() {
  JsonDocument d;
  d["rssi"] = WiFi.RSSI(); d["ssid"] = WiFi.SSID(); d["ip"] = WiFi.localIP().toString();
  d["uptime"] = millis() / 1000; d["heap"] = ESP.getFreeHeap();
  String s; serializeJson(d, s);
  mqttPublish("state/info", s, true, 0);
}

void publishEvent(const char* type, const char* detail) {
  JsonDocument d; d["type"] = type; if (detail) d["detail"] = detail; d["ts"] = isoNow();
  String s; serializeJson(d, s); mqttPublish("events", s, false);
}

void configAck(const String& op, const char* kind, const char* stage, const char* detail = "") {
  JsonDocument d; d["opId"] = op; d["kind"] = kind; d["stage"] = stage; d["detail"] = detail;
  String s; serializeJson(d, s); mqttPublish("config/ack", s, false);
}

static void mqttEvent(void*, esp_event_base_t, int32_t id, void* data) {
  auto* e = (esp_mqtt_event_handle_t)data;
  switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED:
      mqttUp = true;
      esp_mqtt_client_subscribe(mq, (topicBase + "commands/#").c_str(), 1);
      break;
    case MQTT_EVENT_DISCONNECTED: mqttUp = false; break;
    case MQTT_EVENT_DATA: {
      if (e->current_data_offset != 0 || e->total_data_len >= (int)sizeof(InMsg::data) || e->topic_len >= (int)sizeof(InMsg::topic)) break; // drop oversize
      static InMsg m;
      memcpy(m.topic, e->topic, e->topic_len); m.topic[e->topic_len] = 0;
      memcpy(m.data, e->data, e->data_len); m.data[e->data_len] = 0; m.len = e->data_len;
      xQueueSend(inQ, &m, 0); // bounded; drops if loop is busy
      break;
    }
    default: break;
  }
}

void mqttStart() {
  if (mq) { esp_mqtt_client_stop(mq); esp_mqtt_client_destroy(mq); mq = nullptr; }
  mqttUp = false;
  topicBase = "iot/v1/devices/" + cfg.deviceId + "/";
  static String willTopic; willTopic = topicBase + "state/availability";
  static String uri; uri = cfg.broker;
  static String user; user = cfg.deviceId;
  static String pw; pw = cfg.mqttPass;
  esp_mqtt_client_config_t c = {};
  c.broker.address.uri = uri.c_str();
  c.broker.verification.certificate = BROKER_CA_PEM;
  // The current EMQX server cert is the stock demo cert (CN=Server); chain is
  // verified against the pinned CA but the hostname cannot match. Set to false
  // after installing a real certificate for the broker hostname.
  c.broker.verification.skip_cert_common_name_check = SKIP_CERT_CN_CHECK;
  c.credentials.username = user.c_str();
  c.credentials.client_id = user.c_str();
  c.credentials.authentication.password = pw.c_str();
  c.session.keepalive = 30;
  c.session.disable_clean_session = false;
  c.session.last_will.topic = willTopic.c_str();
  c.session.last_will.msg = "{\"online\":false}";
  c.session.last_will.qos = 1;
  c.session.last_will.retain = 1;
  c.network.reconnect_timeout_ms = 5000;
  c.network.timeout_ms = 10000;
  c.buffer.size = 2048;
  mq = esp_mqtt_client_init(&c);
  esp_mqtt_client_register_event(mq, MQTT_EVENT_ANY, mqttEvent, nullptr);
  esp_mqtt_client_start(mq);
}

// ---------------- command handling ----------------
#define DEDUP_N 24
String recentCmd[DEDUP_N]; int recentIdx = 0;
bool seenCmd(const String& id) { for (auto& s : recentCmd) if (s == id) return true; recentCmd[recentIdx] = id; recentIdx = (recentIdx + 1) % DEDUP_N; return false; }

time_t parseIso(const char* s) {
  struct tm tm = {}; if (!s || sscanf(s, "%d-%d-%dT%d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec) != 6) return 0;
  tm.tm_year -= 1900; tm.tm_mon -= 1; return mktime(&tm); // TZ is UTC
}

void handleRelayCmd(int chId, JsonDocument& d) {
  int i = chIndex(chId);
  const char* cid = d["commandId"] | "";
  if (!*cid) return;
  if (i < 0) { return; }
  if (cfg.ch[i].kind != K_RELAY) { publishRelay(i, cid, "rejected", "channel is an input"); return; }
  if (seenCmd(cid)) { publishRelay(i, cid, "duplicate"); return; }
  if (!timeValid()) { publishRelay(i, cid, "rejected", "device clock not synced"); return; }
  time_t exp = parseIso(d["expiresAt"] | "");
  if (exp == 0 || time(nullptr) > exp + 2) { publishRelay(i, cid, "expired"); publishEvent("command_expired", cid); return; }
  const char* st = d["requestedState"] | "";
  bool on;
  if (!strcmp(st, "ON")) on = true; else if (!strcmp(st, "OFF")) on = false; else { publishRelay(i, cid, "rejected", "bad state"); return; }
  relayOn[i] = on; driveRelay(i);
  int ao = d["autoOffSec"] | 0;
  autoOffAt[i] = (on && ao > 0) ? (millis() + (uint32_t)ao * 1000u) | 1u : 0;
  saveRelayStates();
  publishRelay(i, cid, "applied");
}

void handleChannelsCfg(JsonDocument& d) {
  String op = d["opId"] | "";
  long exp = d["expiresAt"] | 0L;
  if (timeValid() && time(nullptr) > exp + 2) { configAck(op, "channels", "rejected", "expired"); return; }
  JsonArray arr = d["channels"].as<JsonArray>();
  if (arr.isNull() || arr.size() == 0 || arr.size() > MAX_CH) { configAck(op, "channels", "rejected", "bad channel count"); return; }
  ChannelCfg n[MAX_CH]; int nn = 0; bool used[40] = {};
  for (JsonObject o : arr) {
    int g = o["gpio"] | -1, id = o["id"] | 0;
    const char* kn = o["kind"] | "relay";
    int k = !strcmp(kn, "input") ? K_INPUT : !strcmp(kn, "analog") ? K_ANALOG : !strcmp(kn, "relay") ? K_RELAY : -1;
    if (k < 0) { configAck(op, "channels", "rejected", "unknown kind"); return; }
    if (!pinOk(g, k)) { configAck(op, "channels", "rejected", "gpio not allowed for this kind"); return; }
    if (used[g]) { configAck(op, "channels", "rejected", "duplicate gpio"); return; }
    for (int k = 0; k < nn; k++) if (n[k].id == id) { configAck(op, "channels", "rejected", "duplicate id"); return; }
    used[g] = true;
    const char* p = o["policy"] | "off";
    n[nn++] = {(uint8_t)id, (uint8_t)g, (bool)(o["activeLow"] | true), (uint8_t)(k != K_RELAY ? 0 : !strcmp(p, "on") ? 1 : !strcmp(p, "restore") ? 2 : 0), (uint8_t)k};
  }
  // turn everything OFF and release old pins before applying new map
  for (int i = 0; i < cfg.nch; i++) { relayOn[i] = false; driveRelay(i); }
  for (int i = 0; i < cfg.nch; i++) { bool keep = false; for (int k = 0; k < nn; k++) keep |= n[k].gpio == cfg.ch[i].gpio; if (!keep) pinMode(cfg.ch[i].gpio, INPUT); }
  memcpy(cfg.ch, n, sizeof(ChannelCfg) * nn); cfg.nch = nn;
  for (int i = 0; i < nn; i++) { relayOn[i] = false; autoOffAt[i] = 0; analogVal[i] = -1; inChangedAt[i] = 0; }
  initRelays(); saveChannels(); saveRelayStates();
  configAck(op, "channels", "applied");
  publishBirth();
  for (int i = 0; i < cfg.nch; i++) publishRelay(i, nullptr, "config");
}

// ---------------- Wi-Fi state machine ----------------
enum WState { W_IDLE, W_CONNECTING, W_UP, W_CAND_TRY, W_ROLLBACK, W_PORTAL };
WState wstate = W_IDLE;
uint32_t wDeadline = 0, nextTry = 0, backoff = 2000;
String candSsid, candPass, candOp;
uint32_t portalUntil = 0;

void wifiBegin(const String& s, const String& p) { WiFi.disconnect(true, false); delay(50); WiFi.mode(WIFI_STA); WiFi.begin(s.c_str(), p.c_str()); }

void handleWifiCfg(JsonDocument& d) {
  String op = d["opId"] | "";
  long exp = d["expiresAt"] | 0L;
  if (!timeValid() || time(nullptr) > exp) { configAck(op, "wifi", "failed", "expired or clock not synced"); return; }
  JsonObject sealed = d["sealed"];
  String plain;
  String aad = cfg.deviceId + "|" + op + "|" + String(exp);
  if (!sb_open(devPriv, op, aad, sealed["epk"] | "", sealed["nonce"] | "", sealed["ct"] | "", plain)) {
    configAck(op, "wifi", "failed", "decryption/authentication failed"); return;
  }
  JsonDocument w;
  if (deserializeJson(w, plain)) { configAck(op, "wifi", "failed", "bad payload"); return; }
  candSsid = w["ssid"] | ""; candPass = w["pass"] | ""; candOp = op;
  for (size_t k = 0; k < plain.length(); k++) plain.setCharAt(k, 0);
  if (!candSsid.length()) { configAck(op, "wifi", "failed", "empty ssid"); return; }
  nvs.begin("rh", false); nvs.putString("cssid", candSsid); nvs.putString("cpass", candPass); nvs.putString("cop", candOp); nvs.end();
  configAck(op, "wifi", "received");
  configAck(op, "wifi", "switching");
  delay(300);
  Serial.printf("[wifi] switching to candidate '%s'\n", candSsid.c_str());
  wstate = W_CAND_TRY; wDeadline = millis() + 45000;
  wifiBegin(candSsid, candPass);
}

void clearCandidate() { nvs.begin("rh", false); nvs.remove("cssid"); nvs.remove("cpass"); nvs.remove("cop"); nvs.end(); candSsid = candPass = ""; }

// ---------------- local portal ----------------
WebServer web(80);
bool portalOn = false;
uint32_t offlineSince = 0;   // millis when Wi-Fi was first seen down (0 = online)
bool bootTapPending = false; // quick power-cycle counter not yet cleared

// ---- portal helpers
bool portalAuthOk() {   // every write must come from the setup page itself (blocks cross-site form posts)
  String o = web.header("Origin");
  return !o.length() || o == "http://192.168.4.1" || o == "http://" + WiFi.softAPIP().toString();
}
void portalReply(int code, const char* msg) { web.send(code, "application/json", String("{\"ok\":") + (code == 200 ? "true" : "false") + ",\"msg\":\"" + msg + "\"}"); }

// ---- setup page login (NVS "wuser"/"wpass", default admin / admin; session token lives in RAM only)
String webUser() { nvs.begin("rh", true); String u = nvs.getString("wuser", ""); nvs.end(); return u.length() ? u : "admin"; }
String webPass() { nvs.begin("rh", true); String p = nvs.getString("wpass", ""); nvs.end(); return p.length() ? p : "admin"; }
String portalToken;            // empty = nobody logged in
uint32_t loginFails = 0, loginLockUntil = 0;
bool sameStr(const String& a, const String& b) {   // constant-time compare
  uint8_t d = a.length() != b.length(); size_t n = max(a.length(), b.length());
  for (size_t i = 0; i < n; i++) d |= (uint8_t)(i < a.length() ? a[i] : 0) ^ (uint8_t)(i < b.length() ? b[i] : 0);
  return !d;
}
bool guard() {   // logged in + same-origin; replies itself on failure
  if (!portalAuthOk()) { portalReply(403, "origin"); return false; }
  if (!portalToken.length() || !sameStr(web.header("X-Auth"), portalToken)) { portalReply(401, "auth"); return false; }
  return true;
}
void portalRestartSoon() { web.client().flush(); delay(900); ESP.restart(); }
bool validWifiPass(const String& p) { return !p.length() || (p.length() >= 8 && p.length() <= 63); }

void portalStatus() {
  if (!guard()) return;
  JsonDocument d;
  bool up = WiFi.status() == WL_CONNECTED;
  d["fw"] = FW_VERSION; d["chip"] = ESP.getChipModel(); d["mac"] = WiFi.macAddress();
  d["uptime"] = millis() / 1000;
  d["ssid"] = cfg.ssid; d["wifi"] = up;
  if (up) { d["ip"] = WiFi.localIP().toString(); d["rssi"] = WiFi.RSSI(); d["gw"] = WiFi.gatewayIP().toString(); }
  d["deviceId"] = cfg.deviceId; d["broker"] = cfg.broker; d["hasMqtt"] = cfg.mqttPass.length() > 0; d["mqtt"] = (bool)mqttUp;
  d["apSsid"] = apSsid(); d["apIp"] = WiFi.softAPIP().toString();
  d["channels"] = cfg.nch;
  String u = webUser(); d["user"] = u; d["defLogin"] = u == "admin" && webPass() == "admin";
  String out; serializeJson(d, out); web.send(200, "application/json", out);
}

void portalRoutes() {   // registered once; the server keeps them across portal sessions
  web.on("/", HTTP_GET, []() {   // complete page, gzip-compressed (generated portal_i18n.h)
    web.sendHeader("Content-Encoding", "gzip");
    web.sendHeader("Cache-Control", "no-store");
    web.send_P(200, "text/html; charset=utf-8", (const char*)PORTAL_GZ, PORTAL_GZ_LEN);
  });
  // login / logout / change login
  web.on("/login", HTTP_POST, []() {
    if (!portalAuthOk()) return portalReply(403, "origin");
    if (loginLockUntil && (int32_t)(millis() - loginLockUntil) < 0) return portalReply(429, "locked");
    if (!sameStr(web.arg("user"), webUser()) || !sameStr(web.arg("pass"), webPass())) {
      if (++loginFails >= 5) { loginFails = 0; loginLockUntil = millis() + 60000; }
      delay(400); return portalReply(401, "login");
    }
    loginFails = 0; loginLockUntil = 0;
    uint8_t r[16]; esp_fill_random(r, 16); portalToken = "";
    for (uint8_t b : r) { char h[3]; snprintf(h, 3, "%02x", b); portalToken += h; }
    web.send(200, "application/json", "{\"ok\":true,\"token\":\"" + portalToken + "\"}");
  });
  web.on("/logout", HTTP_POST, []() { if (!guard()) return; portalToken = ""; portalReply(200, "bye"); });
  web.on("/auth", HTTP_POST, []() {
    if (!guard()) return;
    String u = web.arg("nuser"), p = web.arg("npass"); u.trim();
    if (!u.length() || u.length() > 32 || p.length() < 5 || p.length() > 63) return portalReply(400, "auth");
    nvs.begin("rh", false); nvs.putString("wuser", u); nvs.putString("wpass", p); nvs.end();
    portalToken = ""; portalReply(200, "relogin");
  });
  web.on("/scan", HTTP_GET, []() {
    if (!guard()) return;
    int n = WiFi.scanNetworks(false, false);
    JsonDocument d; JsonArray a = d.to<JsonArray>();
    for (int i = 0; i < n && i < 25; i++) { JsonObject o = a.add<JsonObject>(); o["ssid"] = WiFi.SSID(i); o["rssi"] = WiFi.RSSI(i); o["open"] = WiFi.encryptionType(i) == WIFI_AUTH_OPEN; }
    WiFi.scanDelete();
    String out; serializeJson(d, out); web.send(200, "application/json", out);
  });
  web.on("/info", HTTP_GET, portalStatus);     // kept for older pages
  web.on("/status", HTTP_GET, portalStatus);

  // Wi-Fi: change / forget
  web.on("/wifi", HTTP_POST, []() {
    if (!guard()) return;
    String ssid = web.arg("ssid"), pass = web.arg("pass");
    if (!ssid.length() || ssid.length() > 32 || !validWifiPass(pass)) return portalReply(400, "wifi");
    nvs.begin("rh", false); nvs.putString("ssid", ssid); nvs.putString("pass", pass); nvs.end();
    portalReply(200, "restart"); portalRestartSoon();
  });
  web.on("/wifi/forget", HTTP_POST, []() {
    if (!guard()) return;
    nvs.begin("rh", false); nvs.remove("ssid"); nvs.remove("pass"); nvs.remove("cssid"); nvs.remove("cpass"); nvs.remove("cop"); nvs.end();
    portalReply(200, "restart"); portalRestartSoon();
  });

  // RelayHub cloud credentials: add / edit / clear
  web.on("/cloud", HTTP_POST, []() {
    if (!guard()) return;
    String dev = web.arg("dev"), mp = web.arg("mpass"), br = web.arg("broker");
    dev.trim(); dev.toLowerCase(); br.trim();
    if (dev.length() < 3 || dev.length() > 32) return portalReply(400, "dev");
    for (char c : dev) if (!isalnum(c) && c != '-') return portalReply(400, "dev");
    if (br.length() && !br.startsWith("mqtt://") && !br.startsWith("mqtts://")) return portalReply(400, "broker");
    if (!mp.length() && !cfg.mqttPass.length()) return portalReply(400, "mpass");
    nvs.begin("rh", false);
    nvs.putString("dev", dev);
    if (mp.length()) nvs.putString("mpass", mp);   // empty = keep the current password
    if (br.length()) nvs.putString("broker", br);
    nvs.end();
    portalReply(200, "restart"); portalRestartSoon();
  });
  web.on("/cloud/clear", HTTP_POST, []() {
    if (!guard()) return;
    nvs.begin("rh", false); nvs.remove("dev"); nvs.remove("mpass"); nvs.remove("broker"); nvs.end();
    portalReply(200, "restart"); portalRestartSoon();
  });

  // this hotspot's own name / password
  web.on("/hotspot", HTTP_POST, []() {
    if (!guard()) return;
    String n = web.arg("apssid"), pw = web.arg("appw");
    n.trim();
    if (n.length() > 32 || (pw.length() && (pw.length() < 8 || pw.length() > 63))) return portalReply(400, "hotspot");
    nvs.begin("rh", false);
    if (n.length()) nvs.putString("apssid", n); else nvs.remove("apssid");
    if (pw.length()) nvs.putString("appw", pw);
    nvs.end();
    portalReply(200, "restart"); portalRestartSoon();
  });

  // factory reset: everything except the firmware (needs the typed word RESET)
  web.on("/factory", HTTP_POST, []() {
    if (!guard()) return;
    if (web.arg("confirm") != "RESET") return portalReply(400, "confirm");
    nvs.begin("rh", false); nvs.clear(); nvs.end();
    portalReply(200, "restart"); portalRestartSoon();
  });

  // legacy single-form save (older cached pages)
  web.on("/save", HTTP_POST, []() {
    if (!guard()) return;
    String ssid = web.arg("ssid"), pass = web.arg("pass"), dev = web.arg("dev"), mp = web.arg("mpass");
    if (!ssid.length() || ssid.length() > 32 || !validWifiPass(pass)) return portalReply(400, "wifi");
    nvs.begin("rh", false);
    nvs.putString("ssid", ssid); nvs.putString("pass", pass);
    if (dev.length()) nvs.putString("dev", dev);
    if (mp.length()) nvs.putString("mpass", mp);
    nvs.end();
    portalReply(200, "restart"); portalRestartSoon();
  });

  // captive portal: phones/PCs probe these URLs; answering with a redirect makes
  // the setup page pop up automatically ("Sign in to network")
  auto toRoot = []() { web.sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/", true); web.send(302, "text/plain", ""); };
  for (const char* u : {"/generate_204", "/gen_204", "/hotspot-detect.html", "/library/test/success.html", "/connecttest.txt",
                        "/ncsi.txt", "/redirect", "/canonical.html", "/success.txt", "/fwlink"}) web.on(u, HTTP_ANY, toRoot);
  web.onNotFound(toRoot);
  const char* keep[] = {"Origin", "X-Auth"};
  web.collectHeaders(keep, 2);
}

DNSServer dns;
bool routesAdded = false;

void portalStart(uint32_t minutes) {
  if (portalOn) { portalUntil = millis() + minutes * 60000; return; }
  String pw = apPassword();
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(apSsid().c_str(), pw.c_str());
  delay(100);
  dns.setErrorReplyCode(DNSReplyCode::NoError);
  dns.start(53, "*", WiFi.softAPIP());          // every name -> this device (captive portal)
  Serial.printf("[portal] AP '%s' password '%s' -> http://%s (%u min)\n", apSsid().c_str(), pw.c_str(), WiFi.softAPIP().toString().c_str(), (unsigned)minutes);
  if (!routesAdded) { portalRoutes(); routesAdded = true; }
  web.begin();
  portalOn = true; portalUntil = millis() + minutes * 60000;
  wstate = W_PORTAL;
}

void portalStop() {
  if (!portalOn) return;
  portalToken = ""; dns.stop(); web.stop(); WiFi.softAPdisconnect(true); WiFi.mode(WIFI_STA); portalOn = false;
  Serial.println("[portal] closed");
}

// ---------------- serial console ----------------
void serialConsole() {
  static String line;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\r') continue;
    if (c != '\n') { if (line.length() < 400) line += c; continue; }
    line.trim();
    // SET <key> <value>      plain text (value may contain spaces, but is trimmed)
    // SETX <key> <hex>       exact bytes, hex encoded - used by the Flasher so no character is lost
    if (line.startsWith("SET ") || line.startsWith("SETX ")) {
      bool hex = line.startsWith("SETX ");
      int st = hex ? 5 : 4;
      int sp = line.indexOf(' ', st);
      String k = line.substring(st, sp > 0 ? sp : line.length()), v = sp > 0 ? line.substring(sp + 1) : "";
      if (hex) {
        String raw; bool ok = v.length() % 2 == 0;
        for (unsigned i = 0; ok && i < v.length(); i += 2) {
          char h[3] = {v[i], v[i + 1], 0}; char* e; long b = strtol(h, &e, 16);
          if (*e || b <= 0) ok = false; else raw += (char)b;
        }
        if (!ok) { Serial.println("ERR bad hex"); line = ""; continue; }
        v = raw;
      }
      const char* key = k == "ssid" ? "ssid" : k == "pass" ? "pass" : k == "dev" ? "dev" : k == "mqttpass" ? "mpass" : k == "broker" ? "broker"
                      : k == "apssid" ? "apssid" : k == "appw" ? "appw" : k == "webuser" ? "wuser" : k == "webpass" ? "wpass" : nullptr;
      const char* bad = nullptr;
      if (!key) bad = "keys: ssid pass dev mqttpass broker apssid appw webuser webpass";
      else if (k == "ssid" && (v.length() < 1 || v.length() > 32)) bad = "ssid must be 1-32 chars";
      else if (k == "pass" && v.length() && (v.length() < 8 || v.length() > 63)) bad = "wifi password must be empty or 8-63 chars";
      else if (k == "apssid" && v.length() > 32) bad = "hotspot name max 32 chars";
      else if (k == "appw" && v.length() && (v.length() < 8 || v.length() > 63)) bad = "hotspot password must be 8-63 chars";
      else if (k == "webuser" && v.length() > 32) bad = "login name max 32 chars";
      else if (k == "webpass" && v.length() && (v.length() < 5 || v.length() > 63)) bad = "login password must be 5-63 chars";
      else if (k == "dev" && v.length() > 32) bad = "device id max 32 chars";
      else if (k == "broker" && v.length() && !v.startsWith("mqtt")) bad = "broker must start with mqtts:// or mqtt://";
      if (bad) Serial.printf("ERR %s\n", bad);
      else { nvs.begin("rh", false); if (v.length()) nvs.putString(key, v); else nvs.remove(key); nvs.end(); Serial.printf("OK %s set\n", k.c_str()); }
    } else if (line == "INFO") {   // one JSON line for the Flasher
      JsonDocument d;
      deserializeJson(d, chipJson());
      d["fw"] = FW_VERSION; d["dev"] = cfg.deviceId; d["ssid"] = cfg.ssid; d["broker"] = cfg.broker;
      d["hasMqttPass"] = cfg.mqttPass.length() > 0; d["apSsid"] = apSsid(); d["webUser"] = webUser();
      d["wifi"] = WiFi.status() == WL_CONNECTED; d["ip"] = WiFi.localIP().toString(); d["mqtt"] = (bool)mqttUp;
      d["channels"] = cfg.nch;
      String s; serializeJson(d, s); Serial.println("INFO " + s);
    } else if (line == "SCAN") {   // nearby 2.4 GHz networks as one JSON line
      int n = WiFi.scanNetworks(false, false);
      JsonDocument d; JsonArray arr = d.to<JsonArray>();
      for (int i = 0; i < n && i < 30; i++) { JsonObject o = arr.add<JsonObject>(); o["ssid"] = WiFi.SSID(i); o["rssi"] = WiFi.RSSI(i); o["open"] = WiFi.encryptionType(i) == WIFI_AUTH_OPEN; }
      WiFi.scanDelete();
      String s; serializeJson(d, s); Serial.println("SCAN " + s);
    } else if (line == "STATUS") {
      Serial.printf("fw=%s dev=%s ssid=%s wifi=%d ip=%s rssi=%d mqtt=%d time=%d mqttpass=%s ap=%s appw=%s\n", FW_VERSION, cfg.deviceId.c_str(), cfg.ssid.c_str(),
        WiFi.status() == WL_CONNECTED, WiFi.localIP().toString().c_str(), WiFi.RSSI(), (int)mqttUp, (int)timeValid(), cfg.mqttPass.length() ? "set" : "missing", apSsid().c_str(), apPassword().c_str());
    } else if (line == "SELFTEST") {   // crypto interop vector generated by backend Go code
      uint8_t tp[32], pub[32]; for (int i = 0; i < 32; i++) tp[i] = i + 1;
      sb_x25519_public(tp, pub);
      String out;
      bool ok = sb_open(tp, "op-selftest", "selftest|op-selftest|1234", "fAzVAlknLjhAn6NVr8tGAKocpXkB284CLkPbsHC/6Bw=", "uf1xMRzWsZT8GA5N", "e9upJQsBY3MKeaD0ughZEpLNYhkg0B1gMH2XnBc=", out);
      Serial.printf("SELFTEST pub=%s (%s) open=%d pt=%s\n", sb_b64encode(pub, 32).c_str(),
        sb_b64encode(pub, 32) == "B6N8vBQgk8i3VdwbEOhstCY3StFqqFPtC9/AsrhtHHw=" ? "match" : "MISMATCH", ok, out.c_str());
    } else if (line == "REBOOT") { ESP.restart();
    } else if (line == "AP") { portalStart(10);
    } else if (line == "FACTORY") { nvs.begin("rh", false); nvs.clear(); nvs.end(); Serial.println("OK erased"); delay(200); ESP.restart();
    } else if (line.length()) Serial.println("ERR commands: SET <k> <v> | SETX <k> <hex> | INFO | SCAN | STATUS | AP | REBOOT | FACTORY");
    line = "";
  }
}

// ---------------- setup / loop ----------------
bool netReady = false;

void setup() {
  loadConfig();
  initRelays();                // relays safe before anything else
  Serial.begin(115200);
  delay(200);
  Serial.printf("\n[RelayHub] fw %s, %d channels, chip %s\n", FW_VERSION, cfg.nch, ESP.getChipModel());
  pinMode(BOOT_BTN, INPUT_PULLUP);
  pinMode(STATUS_LED, OUTPUT);
  inQ = xQueueCreate(8, sizeof(InMsg));
  loadOrCreateKey();
  setenv("TZ", "UTC0", 1); tzset();
  WiFi.persistent(false);
  WiFi.setAutoReconnect(false);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(("relayhub-" + cfg.deviceId).c_str());

  // resume an interrupted Wi-Fi switch after reboot: try candidate first
  nvs.begin("rh", true);
  candSsid = nvs.getString("cssid", ""); candPass = nvs.getString("cpass", ""); candOp = nvs.getString("cop", "");
  nvs.end();

  // count quick power cycles (counter is cleared after TAP_WINDOW_MS of uptime)
  nvs.begin("rh", false);
  uint8_t taps = nvs.getUChar("taps", 0) + 1;
  bool tapPortal = taps >= RESET_TAPS;
  nvs.putUChar("taps", tapPortal ? 0 : taps);
  nvs.end();
  bootTapPending = !tapPortal;
  Serial.printf("[RelayHub] quick power-cycle %u/%u\n", taps, RESET_TAPS);

  if (tapPortal) {
    Serial.println("[RelayHub] power-cycled quickly -> setup hotspot (15 min)");
    portalStart(15);
  } else if (!cfg.ssid.length() || !cfg.deviceId.length() || !cfg.mqttPass.length()) {
    Serial.println("[RelayHub] not provisioned -> setup portal (or use serial SET commands)");
    portalStart(30);
  } else if (candSsid.length()) {
    wstate = W_CAND_TRY; wDeadline = millis() + 45000; wifiBegin(candSsid, candPass);
  } else {
    wstate = W_CONNECTING; wDeadline = millis() + 20000; wifiBegin(cfg.ssid, cfg.pass);
  }
  enableLoopWDT();
}

uint32_t lastInfo = 0, btnDown = 0, lastBlink = 0;
bool wasMqtt = false;

void onNetUp() {
  if (!netReady) {
    netReady = true;
    configTime(0, 0, "pool.ntp.org", "time.google.com");
    mqttStart();
    Serial.printf("[wifi] connected '%s' ip=%s rssi=%d\n", WiFi.SSID().c_str(), WiFi.localIP().toString().c_str(), WiFi.RSSI());
  }
}

void onNetDown() {
  if (netReady) { netReady = false; if (mq) esp_mqtt_client_stop(mq); mqttUp = false; }
}

void loop() {
  serialConsole();
  uint32_t now = millis();

  // physical-presence recovery: hold BOOT 5 s
  if (digitalRead(BOOT_BTN) == LOW) { if (!btnDown) btnDown = now; else if (now - btnDown > 5000 && !portalOn) { portalStart(10); } }
  else btnDown = 0;
  if (portalOn) {
    dns.processNextRequest();
    web.handleClient();
    if ((int32_t)(now - portalUntil) > 0 && WiFi.softAPgetStationNum() > 0) portalUntil = now + 60000; // phone still connected
    if ((int32_t)(now - portalUntil) > 0 && cfg.ssid.length()) { portalStop(); offlineSince = 0; wstate = W_CONNECTING; wDeadline = now + 20000; wifiBegin(cfg.ssid, cfg.pass); }
  }

  bool up = WiFi.status() == WL_CONNECTED;

  // quick power-cycle detector: stayed powered long enough -> normal boot, reset counter
  if (bootTapPending && now > TAP_WINDOW_MS) { bootTapPending = false; nvs.begin("rh", false); nvs.putUChar("taps", 0); nvs.end(); }

  // router down / password changed: open the hotspot for a while, then go back to retrying
  if (up || portalOn || !cfg.ssid.length() || wstate == W_CAND_TRY) offlineSince = 0;
  else if (!offlineSince) offlineSince = now ? now : 1;
  else if (now - offlineSince > OFFLINE_PORTAL_MIN * 60000UL) {
    Serial.println("[wifi] offline too long -> setup hotspot");
    onNetDown(); WiFi.disconnect(true, false); portalStart(PORTAL_WINDOW_MIN);
  }

  switch (wstate) {
    case W_CONNECTING:
      if (up) { wstate = W_UP; backoff = 2000; onNetUp(); }
      else if ((int32_t)(now - wDeadline) > 0) { wstate = W_IDLE; nextTry = now + backoff + (esp_random() % 1000); backoff = min<uint32_t>(backoff * 2, 60000); Serial.printf("[wifi] connect failed, retry in %us\n", (unsigned)(backoff / 1000)); }
      break;
    case W_IDLE:
      if ((int32_t)(now - nextTry) > 0 && cfg.ssid.length()) { wstate = W_CONNECTING; wDeadline = now + 20000; wifiBegin(cfg.ssid, cfg.pass); }
      break;
    case W_UP:
      if (!up) { Serial.println("[wifi] lost"); onNetDown(); wstate = W_IDLE; nextTry = now + 1000; }
      break;
    case W_CAND_TRY:
      if (up) onNetUp();
      if (up && mqttUp) {   // commit only after broker reachable on new network
        nvs.begin("rh", false); nvs.putString("ssid", candSsid); nvs.putString("pass", candPass); nvs.end();
        cfg.ssid = candSsid; cfg.pass = candPass;
        String op = candOp; clearCandidate();
        configAck(op, "wifi", "connected", WiFi.SSID().c_str());
        publishEvent("wifi_committed", WiFi.SSID().c_str());
        Serial.println("[wifi] candidate committed");
        wstate = W_UP; backoff = 2000;
      } else if ((int32_t)(now - wDeadline) > 0) {
        Serial.println("[wifi] candidate failed -> rollback");
        onNetDown(); clearCandidate();
        wstate = W_ROLLBACK; wDeadline = now + 30000; wifiBegin(cfg.ssid, cfg.pass);
      }
      break;
    case W_ROLLBACK:
      if (up) onNetUp();
      if (up && mqttUp) {
        configAck(candOp, "wifi", "rolled_back", "new network unreachable; restored previous network");
        publishEvent("wifi_rolled_back", nullptr);
        wstate = W_UP; backoff = 2000;
      } else if ((int32_t)(now - wDeadline) > 0) {
        Serial.println("[wifi] rollback failed -> recovery portal 10 min, then keep retrying");
        portalStart(10);
      }
      break;
    case W_PORTAL: break;
  }
  if (up && netReady && !mqttUp && wstate == W_UP) { /* esp-mqtt reconnects itself */ }

  // MQTT session events
  if (mqttUp && !wasMqtt) {
    publishBirth();
    for (int i = 0; i < cfg.nch; i++) publishRelay(i, nullptr, "boot");
    publishInfo(); lastInfo = now;
    Serial.println("[mqtt] connected");
  }
  if (!mqttUp && wasMqtt) Serial.println("[mqtt] disconnected");
  wasMqtt = mqttUp;

  InMsg m;
  while (xQueueReceive(inQ, &m, 0) == pdTRUE) {
    JsonDocument d;
    if (deserializeJson(d, m.data, m.len)) continue;
    String t = m.topic;
    String rp = topicBase + "commands/relay/";
    if (t.startsWith(rp)) handleRelayCmd(t.substring(rp.length()).toInt(), d);
    else if (t == topicBase + "commands/config") {
      String ty = d["type"] | "";
      if (ty == "channels") handleChannelsCfg(d);
      else if (ty == "wifi" && wstate == W_UP) handleWifiCfg(d);
    }
  }

  for (int i = 0; i < cfg.nch; i++) if (autoOffAt[i] && (int32_t)(now - autoOffAt[i]) > 0) {
    autoOffAt[i] = 0; relayOn[i] = false; driveRelay(i); saveRelayStates(); publishRelay(i, nullptr, "auto_off");
  }

  // inputs: debounced digital (report on change), analog every 2 s when it moves
  static uint32_t lastAnalog = 0, lastAnalogForce = 0;
  bool doAnalog = now - lastAnalog > 2000, force = now - lastAnalogForce > 60000;
  if (doAnalog) lastAnalog = now;
  if (force) lastAnalogForce = now;
  for (int i = 0; i < cfg.nch; i++) {
    if (cfg.ch[i].kind == K_INPUT) {
      bool v = readInput(i);
      if (v == relayOn[i]) inChangedAt[i] = 0;
      else if (!inChangedAt[i]) inChangedAt[i] = now | 1;
      else if (now - inChangedAt[i] > 50) { relayOn[i] = v; inChangedAt[i] = 0; if (mqttUp) publishRelay(i, nullptr, "input"); }
    } else if (cfg.ch[i].kind == K_ANALOG && doAnalog) {
      int v = analogRead(cfg.ch[i].gpio);
      if (analogVal[i] < 0 || abs(v - analogVal[i]) > 40 || force) { analogVal[i] = v; if (mqttUp) publishRelay(i, nullptr, "sensor"); }
    }
  }

  if (mqttUp && now - lastInfo > 60000) { publishInfo(); lastInfo = now; }

  // status LED: solid = cloud connected, slow blink = wifi only, fast = offline/portal
  uint32_t period = mqttUp ? 0 : (up ? 1000 : 200);
  if (!period) digitalWrite(STATUS_LED, HIGH);
  else if (now - lastBlink > period) { lastBlink = now; digitalWrite(STATUS_LED, !digitalRead(STATUS_LED)); }

  delay(5);
}
