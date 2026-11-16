// RelayHub ESP32 relay node firmware
// Target: ESP32-WROOM-32 (Arduino-ESP32 core 3.x, built on ESP-IDF 5)
// - Relays initialised to safe level BEFORE networking
// - MQTT over TLS (pinned CA) with LWT / birth / heartbeat
// - Command expiry + de-duplication, device-reported state only
// - Remote Wi-Fi change: X25519+HKDF+AES-GCM sealed payload, candidate + rollback
// - Local recovery portal: hold BOOT (GPIO0) 5 s, or first boot / no config
// - Serial console provisioning (SET/STATUS/REBOOT/AP/FACTORY)
// No secrets are compiled in. All credentials live in NVS.

#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <esp_task_wdt.h>
#include <esp_random.h>
#include <time.h>
#include "mqtt_client.h"
#include "secure_box.h"
#include "portal_html.h"
#include "broker_ca.h"

#define FW_VERSION "1.0.0"
#define BOOT_BTN 0
#define STATUS_LED 2          // on-board LED (output only, after boot)
#define MAX_CH 16
#if __has_include("config.h")
#include "config.h"
#else
#include "config.example.h"
#endif

// ---------------- configuration ----------------
struct ChannelCfg { uint8_t id; uint8_t gpio; bool activeLow; uint8_t policy; }; // policy 0=off 1=on 2=restore
struct Cfg {
  String ssid, pass;            // active (last known good) network
  String deviceId, mqttPass, broker;
  ChannelCfg ch[MAX_CH]; uint8_t nch = 0;
} cfg;

static const uint8_t SAFE_GPIO[] = {4, 13, 14, 16, 17, 18, 19, 21, 22, 23, 25, 26, 27, 32, 33};
static const uint8_t DEFAULT_PINS[] = {16, 17, 18, 19, 21, 22, 23, 25};

Preferences nvs;
bool relayOn[MAX_CH];
uint32_t autoOffAt[MAX_CH];   // millis deadline, 0 = none

bool isSafeGpio(int g) { for (auto p : SAFE_GPIO) if (p == g) return true; return false; }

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
      int g = o["g"] | -1;
      if (!isSafeGpio(g)) continue;
      cfg.ch[cfg.nch++] = {(uint8_t)(o["i"] | 0), (uint8_t)g, (bool)(o["l"] | true), (uint8_t)(o["p"] | 0)};
    }
  }
  if (cfg.nch == 0) {
    for (uint8_t i = 0; i < sizeof(DEFAULT_PINS); i++) cfg.ch[cfg.nch++] = {(uint8_t)(i + 1), DEFAULT_PINS[i], true, 0};
  }
  for (int i = 0; i < cfg.nch; i++) {
    uint8_t p = cfg.ch[i].policy;
    relayOn[i] = (p == 1) ? true : (p == 2) ? ((saved >> i) & 1) : false;
    autoOffAt[i] = 0;
  }
}

void saveChannels() {
  JsonDocument d; JsonArray a = d.to<JsonArray>();
  for (int i = 0; i < cfg.nch; i++) { JsonObject o = a.add<JsonObject>(); o["i"] = cfg.ch[i].id; o["g"] = cfg.ch[i].gpio; o["l"] = cfg.ch[i].activeLow; o["p"] = cfg.ch[i].policy; }
  String s; serializeJson(d, s);
  nvs.begin("rh", false); nvs.putString("chs", s); nvs.end();
}

void saveRelayStates() {
  uint32_t m = 0; for (int i = 0; i < cfg.nch; i++) if (relayOn[i]) m |= (1u << i);
  nvs.begin("rh", false);
  if (nvs.getUInt("rstate", 0xFFFFFFFF) != m) nvs.putUInt("rstate", m); // avoid flash wear
  nvs.end();
}

// ---------------- relays ----------------
inline void driveRelay(int i) {
  bool level = relayOn[i] ? !cfg.ch[i].activeLow : cfg.ch[i].activeLow;
  digitalWrite(cfg.ch[i].gpio, level ? HIGH : LOW);
}

void initRelays() {
  // Write the level first, then switch to output, so active-low boards never glitch ON.
  for (int i = 0; i < cfg.nch; i++) { driveRelay(i); pinMode(cfg.ch[i].gpio, OUTPUT); driveRelay(i); }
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
String apPassword() {
  nvs.begin("rh", false);
  String p = nvs.getString("appw", "");
  if (p.length() < 10) {
    const char* al = "abcdefghjkmnpqrstuvwxyz23456789";
    p = ""; for (int i = 0; i < 10; i++) p += al[esp_random() % 31];
    nvs.putString("appw", p);
  }
  nvs.end();
  return p;
}

String apSsid() { uint8_t m[6]; WiFi.macAddress(m); char b[24]; snprintf(b, sizeof b, "RelayHub-%02X%02X", m[4], m[5]); return b; }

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
  d["online"] = true; d["fw"] = FW_VERSION; d["pubkey"] = devPubB64;
  d["ssid"] = WiFi.SSID(); d["ip"] = WiFi.localIP().toString(); d["rssi"] = WiFi.RSSI();
  JsonArray a = d["channels"].to<JsonArray>();
  for (int i = 0; i < cfg.nch; i++) { JsonObject o = a.add<JsonObject>(); o["id"] = cfg.ch[i].id; o["gpio"] = cfg.ch[i].gpio; o["activeLow"] = cfg.ch[i].activeLow; }
  String s; serializeJson(d, s);
  mqttPublish("state/availability", s, true);
}

void publishRelay(int i, const char* cmdId, const char* status, const char* detail = nullptr) {
  JsonDocument d;
  if (cmdId && *cmdId) d["commandId"] = cmdId;
  d["channelId"] = cfg.ch[i].id;
  d["reportedState"] = relayOn[i] ? "ON" : "OFF";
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
    if (!isSafeGpio(g)) { configAck(op, "channels", "rejected", "unsafe gpio"); return; }
    if (used[g]) { configAck(op, "channels", "rejected", "duplicate gpio"); return; }
    for (int k = 0; k < nn; k++) if (n[k].id == id) { configAck(op, "channels", "rejected", "duplicate id"); return; }
    used[g] = true;
    const char* p = o["policy"] | "off";
    n[nn++] = {(uint8_t)id, (uint8_t)g, (bool)(o["activeLow"] | true), (uint8_t)(!strcmp(p, "on") ? 1 : !strcmp(p, "restore") ? 2 : 0)};
  }
  // turn everything OFF and release old pins before applying new map
  for (int i = 0; i < cfg.nch; i++) { relayOn[i] = false; driveRelay(i); }
  for (int i = 0; i < cfg.nch; i++) { bool keep = false; for (int k = 0; k < nn; k++) keep |= n[k].gpio == cfg.ch[i].gpio; if (!keep) pinMode(cfg.ch[i].gpio, INPUT); }
  memcpy(cfg.ch, n, sizeof(ChannelCfg) * nn); cfg.nch = nn;
  for (int i = 0; i < nn; i++) { relayOn[i] = false; autoOffAt[i] = 0; }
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

void portalStart(uint32_t minutes) {
  if (portalOn) { portalUntil = millis() + minutes * 60000; return; }
  String pw = apPassword();
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(apSsid().c_str(), pw.c_str());
  Serial.printf("[portal] AP '%s' password '%s' -> http://192.168.4.1 (%u min)\n", apSsid().c_str(), pw.c_str(), (unsigned)minutes);
  web.on("/", HTTP_GET, []() { web.send_P(200, "text/html", PORTAL_HTML); });
  web.on("/scan", HTTP_GET, []() {
    int n = WiFi.scanNetworks(false, false);
    JsonDocument d; JsonArray a = d.to<JsonArray>();
    for (int i = 0; i < n && i < 25; i++) { JsonObject o = a.add<JsonObject>(); o["ssid"] = WiFi.SSID(i); o["rssi"] = WiFi.RSSI(i); o["open"] = WiFi.encryptionType(i) == WIFI_AUTH_OPEN; }
    String s; serializeJson(d, s); web.send(200, "application/json", s);
  });
  web.on("/info", HTTP_GET, []() {
    JsonDocument d; d["deviceId"] = cfg.deviceId; d["ssid"] = cfg.ssid; d["fw"] = FW_VERSION; d["hasMqtt"] = cfg.mqttPass.length() > 0;
    String s; serializeJson(d, s); web.send(200, "application/json", s);
  });
  web.on("/save", HTTP_POST, []() {
    String ssid = web.arg("ssid"), pass = web.arg("pass"), dev = web.arg("dev"), mp = web.arg("mpass");
    if (!ssid.length() || ssid.length() > 32 || (pass.length() && (pass.length() < 8 || pass.length() > 63))) { web.send(400, "text/plain", "Invalid SSID/password"); return; }
    nvs.begin("rh", false);
    nvs.putString("ssid", ssid); nvs.putString("pass", pass);
    if (dev.length()) nvs.putString("dev", dev);
    if (mp.length()) nvs.putString("mpass", mp);
    nvs.end();
    web.send(200, "text/plain", "Saved. Device restarts and joins the network.");
    delay(800); ESP.restart();
  });
  web.begin();
  portalOn = true; portalUntil = millis() + minutes * 60000;
  wstate = W_PORTAL;
}

void portalStop() {
  if (!portalOn) return;
  web.stop(); WiFi.softAPdisconnect(true); WiFi.mode(WIFI_STA); portalOn = false;
  Serial.println("[portal] closed");
}

// ---------------- serial console ----------------
void serialConsole() {
  static String line;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\r') continue;
    if (c != '\n') { if (line.length() < 300) line += c; continue; }
    line.trim();
    if (line.startsWith("SET ")) {
      int sp = line.indexOf(' ', 4);
      String k = line.substring(4, sp > 0 ? sp : line.length()), v = sp > 0 ? line.substring(sp + 1) : "";
      const char* key = k == "ssid" ? "ssid" : k == "pass" ? "pass" : k == "dev" ? "dev" : k == "mqttpass" ? "mpass" : k == "broker" ? "broker" : nullptr;
      if (key) { nvs.begin("rh", false); nvs.putString(key, v); nvs.end(); Serial.printf("OK %s set\n", k.c_str()); }
      else Serial.println("ERR keys: ssid pass dev mqttpass broker");
    } else if (line == "STATUS") {
      Serial.printf("fw=%s dev=%s ssid=%s wifi=%d ip=%s rssi=%d mqtt=%d time=%d mqttpass=%s ap=%s\n", FW_VERSION, cfg.deviceId.c_str(), cfg.ssid.c_str(),
        WiFi.status() == WL_CONNECTED, WiFi.localIP().toString().c_str(), WiFi.RSSI(), (int)mqttUp, (int)timeValid(), cfg.mqttPass.length() ? "set" : "missing", apSsid().c_str());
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
    } else if (line.length()) Serial.println("ERR commands: SET <k> <v> | STATUS | AP | REBOOT | FACTORY");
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
  Serial.printf("\n[RelayHub] fw %s, %d channels\n", FW_VERSION, cfg.nch);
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

  if (!cfg.ssid.length() || !cfg.deviceId.length() || !cfg.mqttPass.length()) {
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
  if (portalOn) { web.handleClient(); if ((int32_t)(now - portalUntil) > 0 && cfg.ssid.length()) { portalStop(); wstate = W_CONNECTING; wDeadline = now + 20000; wifiBegin(cfg.ssid, cfg.pass); } }

  bool up = WiFi.status() == WL_CONNECTED;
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

  if (mqttUp && now - lastInfo > 60000) { publishInfo(); lastInfo = now; }

  // status LED: solid = cloud connected, slow blink = wifi only, fast = offline/portal
  uint32_t period = mqttUp ? 0 : (up ? 1000 : 200);
  if (!period) digitalWrite(STATUS_LED, HIGH);
  else if (now - lastBlink > period) { lastBlink = now; digitalWrite(STATUS_LED, !digitalRead(STATUS_LED)); }

  delay(5);
}
