/*
  WinixMqtt — UNO R4 WiFi bridge between a Winix-style air purifier MCU and
  Home Assistant (MQTT, with auto-discovery).

  The purifier's OEM WiFi module (I&C WFM60-SFP201) is held in reset through
  Q16, and this sketch takes its place on the MCU's UART:

    MCU -> us  (MCU TX, "CH2" line)  : AT*ICT*<CMD>=<args>\r
    us  -> MCU (MCU RX, "CH1" line)  : *ICT*<CMD>:<reply>\r\n

  Observed on the wire (115200 8N1, 5 V logic):
    MCU: AT*ICT*MCU_READY=1.0.2          module: *ICT*MCU_READY:OK
    MCU: AT*ICT*MIB=32                   module: *ICT*MIB:OK 7596
    MCU: AT*ICT*AWS_SEND=A210 {json}     module: *ICT*AWS_SEND:OK + *ICT*AWS_IND:SEND OK
    MCU: AT*ICT*AWS_SEND=A230 {"E01":"00"}
    cloud command -> MCU:  *ICT*AWS_RECV:A211 <len> {"A04":"03"}
    state request -> MCU:  *ICT*AWS_RECV:A212 0   (seen right after cloud connect)

  Attribute keys (all confirmed on this unit with the scope):
    A02 power 0/1
    A03 mode 01 auto / 02 manual (choosing a fan speed switches to manual)
    A04 fan 01 low / 02 medium / 03 high / 05 turbo / 06 sleep
        (in auto, A04 shows the speed the purifier picked; sleep also turns plasma off)
    A07 plasma 0/1
  Everything else (A05, A21, S07, S08, S14, and A230 E01 "00"/"02") is published raw.

  Wiring: see README.md next to this file.
*/
#include <WiFiS3.h>
#include <ArduinoMqttClient.h>
#include <ArduinoOTA.h>
#include <EEPROM.h>                     // remembers A240 values (filter lifetime) across Arduino restarts                 // upload over WiFi (IDE network port "winix-r4")
#include "arduino_secrets.h"

// ---------- pins ----------
// Serial1 = D0 (RX, from MCU TX) / D1 (TX, to MCU RX through 1 kΩ)
const int PIN_OEM_RESET = 2;   // to Q16's single leg (module RESETn). LOW = OEM module off.

// ---------- MQTT topics ----------
#define BASE "winix"
const char* T_AVAIL   = BASE "/availability";
const char* T_STATE   = BASE "/state";          // latest A210 JSON from the MCU
const char* T_EVENT   = BASE "/event";          // latest A230 JSON (E01 ...)
const char* T_RAWRX   = BASE "/debug/rx";       // every line from the MCU
const char* T_OEM     = BASE "/oem_wifi";       // ON/OFF state of the OEM module
const char* T_LINK    = BASE "/purifier";       // online/offline: is the purifier MCU answering us?
const char* T_SET     = BASE "/set/";           // + power | preset | plasma | raw | oem_wifi | refresh

WiFiClient net;
MqttClient mqtt(net);

String rxLine;
String lastState = "";                     // merged state JSON published on winix/state

// Merged attribute table: A210 (full state), A220 (sensors), A230 (errors), A240 (version/filter life)
const int MAX_KV = 24;
String kvKey[MAX_KV], kvVal[MAX_KV];
int kvCount = 0;

String kvGet(const String& k) {
  for (int i = 0; i < kvCount; i++) if (kvKey[i] == k) return kvVal[i];
  return "";
}
void kvSet(const String& k, const String& vIn) {
  String v = vIn;
  // The first A220 after a purifier boot reports the indicator as "1.0" instead of "01".
  if (k == "S07" && v.indexOf('.') >= 0) { int n = v.toInt(); v = (n < 10 ? "0" : "") + String(n); }
  for (int i = 0; i < kvCount; i++) if (kvKey[i] == k) { kvVal[i] = v; return; }
  if (kvCount < MAX_KV) { kvKey[kvCount] = k; kvVal[kvCount] = v; kvCount++; }
}
// Parse {"K":"V","K2":"V2"} (the MCU only ever sends flat string pairs).
void kvMerge(const String& json) {
  int i = 0;
  while (true) {
    int k0 = json.indexOf('"', i);          if (k0 < 0) break;
    int k1 = json.indexOf('"', k0 + 1);     if (k1 < 0) break;
    int v0 = json.indexOf('"', k1 + 1);     if (v0 < 0) break;
    int v1 = json.indexOf('"', v0 + 1);     if (v1 < 0) break;
    kvSet(json.substring(k0 + 1, k1), json.substring(v0 + 1, v1));
    i = v1 + 1;
  }
}
// The MCU only sends A240 (filter lifetime P01, versions) when *it* boots, so keep a copy in EEPROM.
const int EE_MAGIC_ADDR = 0, EE_DATA_ADDR = 4;
const char* A240_DEFAULT_P01 = "6480";      // filter lifetime (h) captured from this purifier's A240
const uint32_t EE_MAGIC = 0x57494E58;      // "WINX"
struct Saved { char p01[8]; char p04[8]; char v01[8]; char v02[12]; };
void saveA240() {
  Saved d = {};
  kvGet("P01").toCharArray(d.p01, sizeof d.p01);
  kvGet("P04").toCharArray(d.p04, sizeof d.p04);
  kvGet("V01").toCharArray(d.v01, sizeof d.v01);
  kvGet("V02").toCharArray(d.v02, sizeof d.v02);
  EEPROM.put(EE_DATA_ADDR, d);
  EEPROM.put(EE_MAGIC_ADDR, EE_MAGIC);
  Serial.println(F("saved A240 (filter lifetime) to EEPROM"));
}
void loadA240() {
  uint32_t magic = 0;
  EEPROM.get(EE_MAGIC_ADDR, magic);
  if (magic != EE_MAGIC) {
    // Nothing saved yet. The MCU only sends A240 when it boots (it ignores DEVICEREADY /
    // CONNECT OK / A24x requests while running), so start from the values captured on this
    // unit. A real A240 replaces them and is saved.
    kvSet("P01", A240_DEFAULT_P01);
    Serial.println(F("no saved A240 - using captured default filter lifetime"));
    return;
  }
  Saved d;
  EEPROM.get(EE_DATA_ADDR, d);
  d.p01[7] = d.p04[7] = d.v01[7] = d.v02[11] = 0;
  if (d.p01[0]) kvSet("P01", d.p01);
  if (d.p04[0]) kvSet("P04", d.p04);
  if (d.v01[0]) kvSet("V01", d.v01);
  if (d.v02[0]) kvSet("V02", d.v02);
  Serial.print(F("loaded filter lifetime from EEPROM: ")); Serial.println(d.p01);
}

// Merged JSON plus derived, human-friendly fields:
//   aq_text          S07 indicator -> Good / Fair / Poor
//   filter_remaining 100 * (1 - A21 / P01)   (only once P01 is known)
String kvJson() {
  String j = "{";
  for (int i = 0; i < kvCount; i++) {
    if (i) j += ",";
    j += "\"" + kvKey[i] + "\":\"" + kvVal[i] + "\"";
  }
  String ind = kvGet("S07");
  if (ind.length()) {
    int n = ind.toInt();
    j += String(",\"aq_text\":\"") + (n == 1 ? "Good" : n == 2 ? "Fair" : n == 3 ? "Poor" : "Unknown") + "\"";
  }
  long age = kvGet("A21").toInt(), life = kvGet("P01").toInt();
  if (life > 0) {
    long rem = 100 - (100 * age) / life;
    if (rem < 0) rem = 0;
    j += ",\"filter_remaining\":\"" + String(rem) + "\"";
  }
  return j + "}";
}
bool oemEnabled = false;
unsigned long lastStateMs = 0, lastWifiTry = 0, lastMqttTry = 0, lastPollMs = 0;

// Restart detection
const unsigned long POLL_UP_MS   = 30000;  // purifier answering: ask for state this often
const unsigned long POLL_DOWN_MS = 3000;   // purifier silent: re-handshake this often
const unsigned long REPLY_MS     = 3000;   // how long to wait for an A210 after asking
const unsigned long GLITCH_MS    = 1500;   // line quiet this long after junk -> re-handshake
bool purifierUp = false;
unsigned long awaitingSince = 0;           // when we last asked and are still waiting (0 = not waiting)
unsigned long glitchMs = 0;                // last junk byte on the MCU TX line (power edge)

// ------------------------------------------------------------------ MCU side
void toMcu(const String& s) {
  if (oemEnabled) {                    // OEM module owns the MCU RX line; never fight it
    Serial.print(F("(OEM module active, not sent) ")); Serial.println(s);
    return;
  }
  Serial1.print(s);
  Serial1.print("\r\n");
  Serial.print(F("-> MCU: ")); Serial.println(s);
}

// Send an attribute change exactly like the cloud does.
void sendAttrs(const String& json) {
  toMcu("*ICT*AWS_RECV:A211 " + String(json.length()) + " " + json);
}

void requestState() {
  toMcu("*ICT*AWS_RECV:A212 0");
  lastPollMs = millis();
  if (!awaitingSince) awaitingSince = millis();
}

// Pretend to be a freshly booted, cloud-connected OEM module.
void announceModule() {
  toMcu("*ICT*DEVICEREADY");
}

void afterHandshake() {
  toMcu("*ICT*ASSOCIATED:0");
  toMcu("*ICT*AWS_IND:MQTT OK");
  toMcu("*ICT*AWS_IND:SUBSCRIBE OK");
  toMcu("*ICT*AWS_IND:CONNECT OK");      // OEM module sends this too; MCU may then send A240 (filter lifetime)
  requestState();
}

// Pairing request (long-press WI-FI on the purifier): the OEM module would reboot into AP mode.
// Play along: pretend to start the AP, then immediately "reconnect".
bool apPending = false;
void finishFakeAp() {
  toMcu("*ICT*AP_STOPED:OK");             // sic - that's the OEM spelling
  toMcu("*ICT*ASSOCIATED:0");
  toMcu("*ICT*IPALLOCATED:" + WiFi.localIP().toString() + " 255.255.255.0 0.0.0.0 0.0.0.0");
  toMcu("*ICT*AWS_IND:CONNECT OK");
  requestState();
}

void publish(const char* topic, const String& payload, bool retain = true) {
  if (!mqtt.connected()) return;
  mqtt.beginMessage(topic, payload.length(), retain);
  mqtt.print(payload);
  mqtt.endMessage();
}

void setLink(bool up) {
  if (up == purifierUp) return;
  purifierUp = up;
  Serial.println(up ? F("** purifier link UP") : F("** purifier link DOWN - re-handshaking every 3 s"));
  publish(T_LINK, up ? "online" : "offline");
}

// Purifier (re)started or we lost it: redo the whole module start-up.
void rehandshake(const __FlashStringHelper* why) {
  Serial.print(F("** re-handshake: ")); Serial.println(why);
  announceModule();
  requestState();
}

void handleMcuLine(const String& line) {
  Serial.print(F("<- MCU: ")); Serial.println(line);
  publish(T_RAWRX, line, false);
  if (!line.startsWith("AT*ICT*")) return;

  String body = line.substring(7);                    // CMD=args
  int eq = body.indexOf('=');
  String cmd  = eq < 0 ? body : body.substring(0, eq);
  String args = eq < 0 ? "" : body.substring(eq + 1);

  if (cmd == "MCU_READY") {
    toMcu("*ICT*MCU_READY:OK");
    if (apPending) { apPending = false; toMcu("*ICT*AP_STARTED:OK"); delay(500); finishFakeAp(); }
  } else if (cmd == "SMODE") {             // user asked the purifier to (re)pair WiFi
    toMcu("*ICT*SMODE:OK");
    apPending = true;
    delay(300);
    announceModule();                      // "rebooted"; MCU answers MCU_READY
  } else if (cmd == "MIB") {
    toMcu("*ICT*MIB:OK 7596");                         // replayed from the OEM module
    afterHandshake();
  } else if (cmd == "AWS_SEND") {
    toMcu("*ICT*AWS_SEND:OK");
    toMcu("*ICT*AWS_IND:SEND OK");
    int sp = args.indexOf(' ');
    String type = sp < 0 ? args : args.substring(0, sp);
    String json = sp < 0 ? "" : args.substring(sp + 1);
    json.trim();
    if (type == "A102") {                  // MCU says "WiFi disconnect": redo the handshake
      toMcu("*ICT*AWS_IND:DISCONNECTED");
      rehandshake(F("MCU requested disconnect (A102)"));
      return;
    }
    // A210 full state, A220 sensor update, A230 error code, A240 version + filter lifetime
    String oldP01 = kvGet("P01");
    kvMerge(json);
    if (type == "A240" && kvGet("P01") != oldP01) saveA240();
    lastState = kvJson(); lastStateMs = millis();
    awaitingSince = 0;
    setLink(true);
    publish(T_STATE, lastState);
    if (type == "A230") publish(T_EVENT, json);
  } else {
    toMcu("*ICT*" + cmd + ":OK");                      // unknown request: generic ack
  }
}

void pollMcu() {
  while (Serial1.available()) {
    char c = Serial1.read();
    if (c == 0 || (uint8_t)c >= 0x80) {          // junk = line went low/high (power edge)
      glitchMs = millis();
      rxLine = "";
      continue;
    }
    if (c == '\r' || c == '\n') {
      if (rxLine.length()) handleMcuLine(rxLine);
      rxLine = "";
    } else if (rxLine.length() < 400) {
      rxLine += c;
    }
  }
}

// ------------------------------------------------------------------ OEM module control
void setOem(bool on) {
  oemEnabled = on;
  if (on) {
    pinMode(1, INPUT);                    // let go of the MCU RX line (D1) - module drives it now
    pinMode(PIN_OEM_RESET, INPUT);        // release RESETn: board pull-up boots the module
  } else {
    pinMode(PIN_OEM_RESET, OUTPUT);
    digitalWrite(PIN_OEM_RESET, LOW);     // hold module in reset
    delay(50);
    Serial1.end();                        // re-attach D1 to the UART and drive the line ourselves
    Serial1.begin(115200);
  }
  publish(T_OEM, on ? "ON" : "OFF");
  Serial.print(F("OEM WiFi module ")); Serial.println(on ? F("ENABLED (we only listen)") : F("held in reset"));
}

// ------------------------------------------------------------------ Home Assistant
String device() {
  return F("\"dev\":{\"ids\":[\"winix_r4\"],\"name\":\"Air Purifier\",\"mf\":\"Winix\",\"mdl\":\"C545-type (UNO R4 bridge)\"},"
           "\"avty_t\":\"winix/availability\"");
}

void discovery(const char* comp, const char* id, const String& cfg) {
  String topic = String("homeassistant/") + comp + "/winix_r4/" + id + "/config";
  String payload = "{" + cfg + ",\"uniq_id\":\"winix_r4_" + id + "\"," + device() + "}";
  mqtt.beginMessage(topic, payload.length(), true);
  mqtt.print(payload);
  mqtt.endMessage();
}

void discoveryRemove(const char* comp, const char* id) {
  String topic = String("homeassistant/") + comp + "/winix_r4/" + id + "/config";
  mqtt.beginMessage(topic, 0, true);
  mqtt.endMessage();
}

// Value template tolerates keys the purifier hasn't sent yet (shows "unknown" instead of errors).
void sensor(const char* id, const char* name, const char* key, const char* extra = "") {
  String cfg = String("\"name\":\"") + name + "\",\"stat_t\":\"winix/state\","
               "\"val_tpl\":\"{{ value_json." + key + " if value_json." + key + " is defined else None }}\"" + extra;
  discovery("sensor", id, cfg);
}

void publishDiscovery() {
  discovery("fan", "fan",
    F("\"name\":null,\"cmd_t\":\"winix/set/power\",\"stat_t\":\"winix/state\","
      "\"stat_val_tpl\":\"{{ 'ON' if value_json.A02 == '1' else 'OFF' }}\","
      "\"pr_mode_cmd_t\":\"winix/set/preset\",\"pr_mode_stat_t\":\"winix/state\","
      "\"pr_mode_val_tpl\":\"{% set m = {'01':'low','02':'medium','03':'high','05':'turbo','06':'sleep'} %}"
      "{{ 'auto' if value_json.A03 == '01' else m.get(value_json.A04, 'low') }}\","
      "\"pr_modes\":[\"auto\",\"low\",\"medium\",\"high\",\"turbo\",\"sleep\"]"));
  discovery("switch", "plasma",
    F("\"name\":\"PlasmaWave\",\"cmd_t\":\"winix/set/plasma\",\"stat_t\":\"winix/state\","
      "\"val_tpl\":\"{{ 'ON' if value_json.A07 == '1' else 'OFF' }}\",\"icon\":\"mdi:creation\""));
  discovery("switch", "oem_wifi",
    F("\"name\":\"OEM WiFi module\",\"cmd_t\":\"winix/set/oem_wifi\",\"stat_t\":\"winix/oem_wifi\","
      "\"ent_cat\":\"config\",\"icon\":\"mdi:wifi-cog\""));
  discovery("binary_sensor", "link",
    F("\"name\":\"Purifier link\",\"stat_t\":\"winix/purifier\",\"pl_on\":\"online\",\"pl_off\":\"offline\","
      "\"dev_cla\":\"connectivity\",\"ent_cat\":\"diagnostic\""));
  discovery("button", "refresh",
    F("\"name\":\"Refresh state\",\"cmd_t\":\"winix/set/refresh\",\"ent_cat\":\"diagnostic\""));
  // Air quality: indicator LED (S07) as text, plus the numeric AQI (S08)
  sensor("air_quality", "Air quality", "aq_text", ",\"icon\":\"mdi:air-filter\"");
  sensor("aqi", "AQI", "S08", ",\"dev_cla\":\"aqi\",\"stat_cla\":\"measurement\"");
  sensor("light", "Light level", "S14", ",\"stat_cla\":\"measurement\",\"icon\":\"mdi:brightness-6\",\"ent_cat\":\"diagnostic\"");
  // Filter: age (A21) and lifetime (P01, from A240) in hours, and % remaining
  sensor("a21", "Filter age", "A21", ",\"dev_cla\":\"duration\",\"unit_of_meas\":\"h\",\"stat_cla\":\"measurement\",\"ent_cat\":\"diagnostic\"");
  sensor("filter_life", "Filter lifetime", "P01", ",\"dev_cla\":\"duration\",\"unit_of_meas\":\"h\",\"ent_cat\":\"diagnostic\"");
  sensor("filter_remaining", "Filter remaining", "filter_remaining", ",\"unit_of_meas\":\"%\",\"stat_cla\":\"measurement\",\"icon\":\"mdi:air-filter\"");
  // A05 = air-quality level in the main state (Winix cloud API "AQI"); same 01/02/03 scale as S07
  sensor("a05", "Air quality level (A05)", "A05", ",\"ent_cat\":\"diagnostic\",\"icon\":\"mdi:air-filter\"");
  sensor("error", "Error code (E01)", "E01", ",\"ent_cat\":\"diagnostic\"");
  // Retire the old placeholder entity from the first version
  discoveryRemove("sensor", "s14");
}

void onMqtt(int size) {
  String topic = mqtt.messageTopic();
  String msg;
  while (mqtt.available()) msg += (char)mqtt.read();
  msg.trim();
  Serial.print(F("MQTT ")); Serial.print(topic); Serial.print(F(" = ")); Serial.println(msg);
  String what = topic.substring(strlen(T_SET));

  if (what == "power") {
    sendAttrs(String("{\"A02\":\"") + (msg == "ON" ? "1" : "0") + "\"}");
  } else if (what == "plasma") {
    sendAttrs(String("{\"A07\":\"") + (msg == "ON" ? "1" : "0") + "\"}");
  } else if (what == "preset") {
    if (msg == "auto")        sendAttrs("{\"A03\":\"01\"}");
    else {
      const char* v = msg == "low" ? "01" : msg == "medium" ? "02" : msg == "high" ? "03"
                    : msg == "turbo" ? "05" : msg == "sleep" ? "06" : nullptr;
      if (v) sendAttrs(String("{\"A04\":\"") + v + "\"}");   // same single key the app sends
    }
  } else if (what == "raw") {                 // e.g. {"A04":"03"}
    sendAttrs(msg);
  } else if (what == "oem_wifi") {
    setOem(msg == "ON");
    if (msg != "ON") { delay(200); announceModule(); }
  } else if (what == "mcu_line") {          // debug: send any raw line, e.g. *ICT*AWS_IND:CONNECT OK
    toMcu(msg);
  } else if (what == "refresh") {
    requestState();
  }
}

// ------------------------------------------------------------------ network
bool offlineMode() { return String(SECRET_SSID) == "your-wifi-name"; }

bool otaStarted = false;

void ensureNetwork() {
  if (offlineMode()) return;           // secrets not filled in: USB-serial test mode only
  if (WiFi.status() != WL_CONNECTED) {
    otaStarted = false;
    if (millis() - lastWifiTry < 10000 && lastWifiTry) return;
    lastWifiTry = millis();
    Serial.print(F("WiFi connecting to ")); Serial.println(SECRET_SSID);
    WiFi.begin(SECRET_SSID, SECRET_PASS);
    return;
  }
  if (!otaStarted) {
    if (WiFi.localIP() == IPAddress(0, 0, 0, 0)) return;   // wait for DHCP before advertising
    // OTA upload server: shows up in the Arduino IDE as a network port.
    ArduinoOTA.begin(WiFi.localIP(), "winix-r4", SECRET_OTA_PASS, InternalStorage);
    otaStarted = true;
    Serial.print(F("OTA ready at ")); Serial.println(WiFi.localIP());
  }
  if (mqtt.connected()) return;
  if (millis() - lastMqttTry < 5000 && lastMqttTry) return;
  lastMqttTry = millis();
  mqtt.setId("winix-r4");
  mqtt.setUsernamePassword(SECRET_MQTT_USER, SECRET_MQTT_PASS);
  mqtt.beginWill(T_AVAIL, true, 1);
  mqtt.print("offline");
  mqtt.endWill();
  Serial.print(F("MQTT connecting to ")); Serial.println(SECRET_MQTT_HOST);
  if (!mqtt.connect(SECRET_MQTT_HOST, SECRET_MQTT_PORT)) {
    Serial.print(F("MQTT failed, error ")); Serial.println(mqtt.connectError());
    return;
  }
  publish(T_AVAIL, "online");
  publish(BASE "/firmware", F(__DATE__ " " __TIME__));   // build stamp: confirms which upload is running
  publishDiscovery();
  publish(T_OEM, oemEnabled ? "ON" : "OFF");
  publish(T_LINK, purifierUp ? "online" : "offline");
  if (lastState.length()) publish(T_STATE, lastState);
  mqtt.subscribe(BASE "/set/#");
  Serial.println(F("MQTT connected"));
}

// ------------------------------------------------------------------ USB console
// Type in Serial Monitor (115200, "Newline"):
//   power on|off   fan low|medium|high|turbo|sleep   auto   plasma on|off
//   raw {"A04":"03"}   refresh   hello   oem on|off
String usbLine;
void handleConsole(String c) {
  c.trim();
  Serial.print(F("> ")); Serial.println(c);
  if (c == "power on")        sendAttrs("{\"A02\":\"1\"}");
  else if (c == "power off")  sendAttrs("{\"A02\":\"0\"}");
  else if (c == "plasma on")  sendAttrs("{\"A07\":\"1\"}");
  else if (c == "plasma off") sendAttrs("{\"A07\":\"0\"}");
  else if (c == "auto")       sendAttrs("{\"A03\":\"01\"}");
  else if (c.startsWith("fan ")) {
    String m = c.substring(4);
    const char* v = m == "low" ? "01" : m == "medium" ? "02" : m == "high" ? "03"
                  : m == "turbo" ? "05" : m == "sleep" ? "06" : nullptr;
    if (v) sendAttrs(String("{\"A04\":\"") + v + "\"}"); else Serial.println(F("fan low|medium|high|turbo|sleep"));
  }
  else if (c.startsWith("raw ")) sendAttrs(c.substring(4));
  else if (c == "refresh")    requestState();
  else if (c == "hello")      announceModule();
  else if (c == "oem on")     setOem(true);
  else if (c == "oem off")    { setOem(false); delay(200); announceModule(); }
  else if (c == "link")       Serial.println(purifierUp ? F("purifier link UP") : F("purifier link DOWN"));
  else if (c == "state")      { Serial.print(F("last state: ")); Serial.println(lastState.length() ? lastState : String("(none yet)")); }
  else Serial.println(F("commands: power on|off, fan low|medium|high|turbo|sleep, auto, plasma on|off, raw {json}, refresh, hello, state, oem on|off"));
}

void pollConsole() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\r' || c == '\n') { if (usbLine.length()) handleConsole(usbLine); usbLine = ""; }
    else if (usbLine.length() < 200) usbLine += c;
  }
}

// ------------------------------------------------------------------ restart detection
void superviseLink() {
  unsigned long now = millis();
  // 1) Junk on the line (purifier power going away / coming back): once it has
  //    been quiet for GLITCH_MS, assume a fresh MCU boot and redo the start-up.
  if (glitchMs && now - glitchMs > GLITCH_MS) {
    glitchMs = 0;
    rehandshake(F("line glitch (purifier power edge?)"));
    return;
  }
  // 2) Asked for state and got nothing back -> purifier is off / restarting.
  if (awaitingSince && now - awaitingSince > REPLY_MS) {
    awaitingSince = 0;
    setLink(false);
  }
  // 3) Periodic probe: slow when healthy, fast (with full handshake) when down.
  if (now - lastPollMs > (purifierUp ? POLL_UP_MS : POLL_DOWN_MS)) {
    if (purifierUp) requestState();
    else rehandshake(F("no reply from purifier"));
  }
}

// ------------------------------------------------------------------ main
void setup() {
  Serial.begin(115200);                // USB debug console
  Serial1.begin(115200);               // purifier MCU
  mqtt.onMessage(onMqtt);
  loadA240();
  oemEnabled = true;                   // so setOem(false) below does the full takeover
  setOem(false);                       // take over from the OEM module
  delay(300);
  Serial.println(offlineMode() ? F("WinixMqtt: TEST MODE (no WiFi secrets) - type 'help'")
                               : F("WinixMqtt: starting"));
  announceModule();                    // MCU answers with MCU_READY -> MIB -> state
}

void loop() {
  pollMcu();
  pollConsole();
  ensureNetwork();
  if (otaStarted) ArduinoOTA.poll();
  mqtt.poll();
  if (!oemEnabled) superviseLink();
}
