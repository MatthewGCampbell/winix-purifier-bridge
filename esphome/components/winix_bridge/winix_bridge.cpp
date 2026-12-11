#include "winix_bridge.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "esphome/core/log.h"

#ifdef USE_NETWORK
#include "esphome/components/network/util.h"
#endif

#ifdef USE_ESP32
#include "driver/gpio.h"
#include "esp_private/gpio.h"
#include "soc/io_mux_reg.h"
#endif

namespace esphome::winix_bridge {

static const char *const TAG = "winix_bridge";
static const std::string EMPTY;

// ------------------------------------------------------------------ attribute table

const std::string &WinixBridge::kv_get_(const char *key) const {
  for (const auto &kv : this->kv_) {
    if (kv.first == key)
      return kv.second;
  }
  return EMPTY;
}

void WinixBridge::kv_set_(const std::string &key, const std::string &value_in) {
  std::string value = value_in;
  // The first A220 after a purifier boot reports the indicator as "1.0" instead of "01".
  if (key == "S07" && value.find('.') != std::string::npos) {
    char buf[8];
    snprintf(buf, sizeof(buf), "%02d", (int) strtol(value.c_str(), nullptr, 10));
    value = buf;
  }
  for (auto &kv : this->kv_) {
    if (kv.first == key) {
      kv.second = value;
      return;
    }
  }
  if (this->kv_.size() < MAX_KV)
    this->kv_.emplace_back(key, value);
}

// Parse {"K":"V","K2":"V2"} (the MCU only ever sends flat string pairs).
void WinixBridge::kv_merge_(const std::string &json) {
  size_t i = 0;
  while (true) {
    size_t k0 = json.find('"', i);
    if (k0 == std::string::npos)
      break;
    size_t k1 = json.find('"', k0 + 1);
    if (k1 == std::string::npos)
      break;
    size_t v0 = json.find('"', k1 + 1);
    if (v0 == std::string::npos)
      break;
    size_t v1 = json.find('"', v0 + 1);
    if (v1 == std::string::npos)
      break;
    this->kv_set_(json.substr(k0 + 1, k1 - k0 - 1), json.substr(v0 + 1, v1 - v0 - 1));
    i = v1 + 1;
  }
}

void WinixBridge::save_a240_() {
  SavedA240 d{};
  strncpy(d.p01, this->kv_get_("P01").c_str(), sizeof(d.p01) - 1);
  strncpy(d.p04, this->kv_get_("P04").c_str(), sizeof(d.p04) - 1);
  strncpy(d.v01, this->kv_get_("V01").c_str(), sizeof(d.v01) - 1);
  strncpy(d.v02, this->kv_get_("V02").c_str(), sizeof(d.v02) - 1);
  if (this->pref_.save(&d)) {
    ESP_LOGI(TAG, "Saved A240 (filter lifetime %s h) to flash", d.p01);
  } else {
    ESP_LOGW(TAG, "Could not save A240 to flash");
  }
}

void WinixBridge::load_a240_() {
  SavedA240 d{};
  if (!this->pref_.load(&d)) {
    // Nothing saved yet. The MCU only sends A240 when it boots (it ignores DEVICEREADY /
    // CONNECT OK / A24x requests while running), so start from the value captured on this
    // unit. A real A240 replaces it and is saved.
    this->kv_set_("P01", to_string(this->default_filter_lifetime_));
    ESP_LOGI(TAG, "No saved A240 - using default filter lifetime %u h", (unsigned) this->default_filter_lifetime_);
    return;
  }
  d.p01[sizeof(d.p01) - 1] = d.p04[sizeof(d.p04) - 1] = d.v01[sizeof(d.v01) - 1] = d.v02[sizeof(d.v02) - 1] = 0;
  if (d.p01[0])
    this->kv_set_("P01", d.p01);
  if (d.p04[0])
    this->kv_set_("P04", d.p04);
  if (d.v01[0])
    this->kv_set_("V01", d.v01);
  if (d.v02[0])
    this->kv_set_("V02", d.v02);
  ESP_LOGI(TAG, "Loaded filter lifetime from flash: %s h", d.p01);
}

// ------------------------------------------------------------------ MCU side

void WinixBridge::to_mcu_(const std::string &line) {
  if (this->oem_enabled_) {  // OEM module owns the MCU RX line; never fight it
    ESP_LOGD(TAG, "(OEM module active, not sent) %s", line.c_str());
    return;
  }
  this->write_str(line.c_str());
  this->write_str("\r\n");
  ESP_LOGD(TAG, "-> MCU: %s", line.c_str());
}

void WinixBridge::send_attrs(const std::string &json) {
  this->to_mcu_("*ICT*AWS_RECV:A211 " + to_string(json.length()) + " " + json);
}

void WinixBridge::request_state() {
  this->to_mcu_("*ICT*AWS_RECV:A212 0");
  this->last_poll_ms_ = millis();
  if (!this->awaiting_) {
    this->awaiting_ = true;
    this->awaiting_since_ = millis();
  }
}

void WinixBridge::announce_module() { this->to_mcu_("*ICT*DEVICEREADY"); }

void WinixBridge::after_handshake_() {
  this->to_mcu_("*ICT*ASSOCIATED:0");
  this->to_mcu_("*ICT*AWS_IND:MQTT OK");
  this->to_mcu_("*ICT*AWS_IND:SUBSCRIBE OK");
  this->to_mcu_("*ICT*AWS_IND:CONNECT OK");  // OEM module sends this too; MCU may then send A240
  this->request_state();
}

// Pairing request (long-press WI-FI on the purifier): the OEM module would reboot into AP mode.
// Play along: pretend to start the AP, then immediately "reconnect".
void WinixBridge::finish_fake_ap_() {
  char ip[48] = "0.0.0.0";
#ifdef USE_NETWORK
  char buf[network::IP_ADDRESS_BUFFER_SIZE];
  for (auto &addr : network::get_ip_addresses()) {
    if (addr.is_ip4()) {
      strncpy(ip, addr.str_to(buf), sizeof(ip) - 1);
      break;
    }
  }
#endif
  this->to_mcu_("*ICT*AP_STOPED:OK");  // sic - that's the OEM spelling
  this->to_mcu_("*ICT*ASSOCIATED:0");
  this->to_mcu_(std::string("*ICT*IPALLOCATED:") + ip + " 255.255.255.0 0.0.0.0 0.0.0.0");
  this->to_mcu_("*ICT*AWS_IND:CONNECT OK");
  this->request_state();
}

void WinixBridge::set_link_(bool up) {
  if (up == this->purifier_up_)
    return;
  this->purifier_up_ = up;
  if (up) {
    ESP_LOGI(TAG, "Purifier link UP");
  } else {
    ESP_LOGW(TAG, "Purifier link DOWN - re-handshaking every 3 s");
  }
#ifdef USE_BINARY_SENSOR
  if (this->link_binary_sensor_ != nullptr)
    this->link_binary_sensor_->publish_state(up);
#endif
}

// Purifier (re)started or we lost it: redo the whole module start-up.
void WinixBridge::rehandshake_(const char *why) {
  ESP_LOGD(TAG, "Re-handshake: %s", why);
  this->announce_module();
  this->request_state();
}

void WinixBridge::handle_mcu_line_(const std::string &line) {
  ESP_LOGD(TAG, "<- MCU: %s", line.c_str());
  if (line.rfind("AT*ICT*", 0) != 0)
    return;

  std::string body = line.substr(7);  // CMD=args
  size_t eq = body.find('=');
  std::string cmd = eq == std::string::npos ? body : body.substr(0, eq);
  std::string args = eq == std::string::npos ? "" : body.substr(eq + 1);

  if (cmd == "MCU_READY") {
    this->to_mcu_("*ICT*MCU_READY:OK");
    if (this->ap_pending_) {
      this->ap_pending_ = false;
      this->to_mcu_("*ICT*AP_STARTED:OK");
      this->set_timeout("fake_ap", 500, [this]() { this->finish_fake_ap_(); });
    }
  } else if (cmd == "SMODE") {  // user asked the purifier to (re)pair WiFi
    this->to_mcu_("*ICT*SMODE:OK");
    this->ap_pending_ = true;
    // "rebooted"; MCU answers MCU_READY
    this->set_timeout("announce", 300, [this]() { this->announce_module(); });
  } else if (cmd == "MIB") {
    this->to_mcu_("*ICT*MIB:OK " + to_string(this->module_version_));  // replayed from the OEM module
    this->after_handshake_();
  } else if (cmd == "AWS_SEND") {
    this->to_mcu_("*ICT*AWS_SEND:OK");
    this->to_mcu_("*ICT*AWS_IND:SEND OK");
    size_t sp = args.find(' ');
    std::string type = sp == std::string::npos ? args : args.substr(0, sp);
    std::string json = sp == std::string::npos ? "" : args.substr(sp + 1);
    if (type == "A102") {  // MCU says "WiFi disconnect": redo the handshake
      this->to_mcu_("*ICT*AWS_IND:DISCONNECTED");
      this->rehandshake_("MCU requested disconnect (A102)");
      return;
    }
    // A210 full state, A220 sensor update, A230 error code, A240 version + filter lifetime
    std::string old_p01 = this->kv_get_("P01");
    this->kv_merge_(json);
    if (type == "A240" && this->kv_get_("P01") != old_p01)
      this->save_a240_();
    this->awaiting_ = false;
    this->set_link_(true);
    this->publish_entities_();
  } else {
    this->to_mcu_("*ICT*" + cmd + ":OK");  // unknown request: generic ack
  }
}

void WinixBridge::poll_mcu_() {
  // Bounded per loop() so a noisy line can't starve the rest of the firmware.
  for (int budget = 512; budget > 0 && this->available() > 0; budget--) {
    uint8_t c;
    if (!this->read_byte(&c))
      break;
    if (c == 0 || c >= 0x80) {  // junk = line went low/high (power edge)
      this->glitch_ = true;
      this->glitch_ms_ = millis();
      this->rx_line_.clear();
      continue;
    }
    if (c == '\r' || c == '\n') {
      if (!this->rx_line_.empty()) {
        // Move the line out first: handling it may send replies and re-enter nothing, but keep it tidy.
        std::string line;
        line.swap(this->rx_line_);
        this->handle_mcu_line_(line);
      }
    } else if (this->rx_line_.length() < MAX_LINE) {
      this->rx_line_ += (char) c;
    }
  }
}

// ------------------------------------------------------------------ restart detection

void WinixBridge::supervise_link_() {
  const uint32_t now = millis();
  // 1) Junk on the line (purifier power going away / coming back): once it has
  //    been quiet for GLITCH_MS, assume a fresh MCU boot and redo the start-up.
  if (this->glitch_ && now - this->glitch_ms_ > GLITCH_MS) {
    this->glitch_ = false;
    this->rehandshake_("line glitch (purifier power edge?)");
    return;
  }
  // 2) Asked for state and got nothing back -> purifier is off / restarting.
  if (this->awaiting_ && now - this->awaiting_since_ > REPLY_MS) {
    this->awaiting_ = false;
    this->set_link_(false);
  }
  // 3) Periodic probe: slow when healthy, fast (with full handshake) when down.
  if (now - this->last_poll_ms_ > (this->purifier_up_ ? POLL_UP_MS : POLL_DOWN_MS)) {
    if (this->purifier_up_) {
      this->request_state();
    } else {
      this->rehandshake_("no reply from purifier");
    }
  }
}

// ------------------------------------------------------------------ OEM module control

void WinixBridge::release_tx_() {
#ifdef USE_ESP32
  if (this->tx_gpio_ < 0)
    return;
  // Let go of the MCU RX line - the OEM module drives it now.
  auto pin = static_cast<gpio_num_t>(this->tx_gpio_);
  gpio_func_sel(pin, PIN_FUNC_GPIO);
  gpio_set_direction(pin, GPIO_MODE_INPUT);
  gpio_set_pull_mode(pin, GPIO_FLOATING);
  this->tx_released_ = true;
#endif
}

void WinixBridge::reattach_tx_() {
#ifdef USE_ESP32
  if (!this->tx_released_)
    return;
  // Re-attach the TX pin to the UART and drive the line ourselves again.
  this->parent_->load_settings(false);
  this->tx_released_ = false;
#endif
}

void WinixBridge::set_oem(bool on) {
  if (on && this->oem_reset_pin_ == nullptr) {
    ESP_LOGW(TAG, "No oem_reset_pin configured - the OEM module cannot be re-enabled from here");
    on = false;
  }
  this->cancel_timeout("oem_takeover");
  this->cancel_timeout("announce");
  this->oem_enabled_ = on;
  if (on) {
    this->cancel_timeout("fake_ap");
    this->ap_pending_ = false;
    this->awaiting_ = false;
    this->glitch_ = false;
    this->release_tx_();
    this->oem_reset_pin_->digital_write(true);  // release RESETn: board pull-up boots the module
  } else {
    if (this->oem_reset_pin_ != nullptr)
      this->oem_reset_pin_->digital_write(false);  // hold module in reset
    this->set_timeout("oem_takeover", 50, [this]() { this->reattach_tx_(); });
    // MCU answers DEVICEREADY with MCU_READY -> MIB -> state
    this->set_timeout("announce", 300, [this]() { this->announce_module(); });
  }
#ifdef USE_SWITCH
  if (this->oem_wifi_switch_ != nullptr)
    this->oem_wifi_switch_->publish_state(on);
#endif
  ESP_LOGI(TAG, "OEM WiFi module %s", on ? "ENABLED (we only listen)" : "held in reset");
}

// ------------------------------------------------------------------ entities

#ifdef USE_SENSOR
static void publish_number(sensor::Sensor *sensor, const std::string &value) {
  if (sensor == nullptr || value.empty())
    return;
  char *end = nullptr;
  float v = strtof(value.c_str(), &end);
  if (end == value.c_str())
    return;
  if (!sensor->has_state() || sensor->get_raw_state() != v)
    sensor->publish_state(v);
}
#endif

#ifdef USE_TEXT_SENSOR
static void publish_text(text_sensor::TextSensor *sensor, const char *value) {
  if (sensor == nullptr)
    return;
  if (!sensor->has_state() || sensor->get_raw_state() != value)
    sensor->publish_state(value);
}
#endif

void WinixBridge::publish_entities_() {
  const std::string &power = this->kv_get_("A02");
  const std::string &mode = this->kv_get_("A03");
  const std::string &speed = this->kv_get_("A04");

#ifdef USE_FAN
  if (this->fan_ != nullptr && !power.empty()) {
    const char *preset = "low";
    if (mode == "01") {
      preset = "auto";
    } else if (speed == "02") {
      preset = "medium";
    } else if (speed == "03") {
      preset = "high";
    } else if (speed == "05") {
      preset = "turbo";
    } else if (speed == "06") {
      preset = "sleep";
    }
    this->fan_->update_from_mcu(power == "1", preset);
  }
#endif

#ifdef USE_SWITCH
  const std::string &plasma = this->kv_get_("A07");
  if (this->plasmawave_switch_ != nullptr && !plasma.empty()) {
    bool on = plasma == "1";
    if (!this->plasma_published_ || this->plasmawave_switch_->state != on) {
      this->plasma_published_ = true;
      this->plasmawave_switch_->publish_state(on);
    }
  }
#endif

#ifdef USE_SENSOR
  publish_number(this->aqi_sensor_, this->kv_get_("S08"));
  publish_number(this->light_level_sensor_, this->kv_get_("S14"));
  publish_number(this->filter_age_sensor_, this->kv_get_("A21"));
  publish_number(this->filter_lifetime_sensor_, this->kv_get_("P01"));
  publish_number(this->air_quality_level_sensor_, this->kv_get_("A05"));
  const std::string &age = this->kv_get_("A21");
  long life = strtol(this->kv_get_("P01").c_str(), nullptr, 10);
  if (life > 0 && !age.empty()) {
    long rem = 100 - (100 * strtol(age.c_str(), nullptr, 10)) / life;
    if (rem < 0)
      rem = 0;
    publish_number(this->filter_remaining_sensor_, to_string(rem));
  }
#endif

#ifdef USE_TEXT_SENSOR
  const std::string &indicator = this->kv_get_("S07");
  if (!indicator.empty()) {
    long n = strtol(indicator.c_str(), nullptr, 10);
    publish_text(this->air_quality_text_sensor_, n == 1 ? "Good" : n == 2 ? "Fair" : n == 3 ? "Poor" : "Unknown");
  }
  const std::string &error = this->kv_get_("E01");
  if (!error.empty())
    publish_text(this->error_code_text_sensor_, error.c_str());
  if (!mode.empty())
    publish_text(this->mode_text_sensor_, mode == "01" ? "Auto" : mode == "02" ? "Manual" : mode.c_str());
  if (!speed.empty()) {
    publish_text(this->fan_speed_text_sensor_, speed == "01"   ? "Low"
                                               : speed == "02" ? "Medium"
                                               : speed == "03" ? "High"
                                               : speed == "05" ? "Turbo"
                                               : speed == "06" ? "Sleep"
                                                               : speed.c_str());
  }
#endif
}

// ------------------------------------------------------------------ component

void WinixBridge::setup() {
  this->rx_line_.reserve(128);
  this->pref_ = global_preferences->make_preference<SavedA240>(fnv1_hash("winix_bridge.a240"));
  this->load_a240_();
  if (this->oem_reset_pin_ != nullptr) {
    this->oem_reset_pin_->digital_write(false);
    this->oem_reset_pin_->setup();
  }
#ifdef USE_BINARY_SENSOR
  if (this->link_binary_sensor_ != nullptr)
    this->link_binary_sensor_->publish_initial_state(false);
#endif
  this->last_poll_ms_ = millis();
  this->set_oem(false);  // take over from the OEM module, then announce ourselves
}

void WinixBridge::loop() {
  this->poll_mcu_();
  if (!this->oem_enabled_)
    this->supervise_link_();
}

void WinixBridge::dump_config() {
  ESP_LOGCONFIG(TAG, "Winix bridge:");
  LOG_PIN("  OEM module RESETn pin: ", this->oem_reset_pin_);
  ESP_LOGCONFIG(TAG,
                "  Default filter lifetime: %u h\n"
                "  Module version (MIB reply): %u\n"
                "  Purifier link: %s\n"
                "  OEM WiFi module: %s",
                (unsigned) this->default_filter_lifetime_, (unsigned) this->module_version_,
                this->purifier_up_ ? "UP" : "DOWN", this->oem_enabled_ ? "enabled" : "held in reset");
}

// ------------------------------------------------------------------ fan / switch

#ifdef USE_FAN
void WinixFan::update_from_mcu(bool on, const char *preset) {
  bool changed = !this->published_ || on != this->state;
  this->state = on;
  if (this->set_preset_mode_(preset))
    changed = true;
  if (changed) {
    this->published_ = true;
    this->publish_state();
  }
}

// Nothing is published optimistically: the MCU answers every change with a full
// A210 within a few ms, and that report is what updates the entity.
void WinixFan::control(const fan::FanCall &call) {
  auto state = call.get_state();
  if (state.has_value() && (*state != this->state || !this->parent_->is_link_up()))
    this->parent_->send_attrs(*state ? R"({"A02":"1"})" : R"({"A02":"0"})");

  if (call.has_preset_mode()) {
    const char *preset = call.get_preset_mode();
    if (strcmp(preset, "auto") == 0) {
      this->parent_->send_attrs(R"({"A03":"01"})");
    } else {
      // Choosing a speed switches the purifier to manual - same single key the app sends.
      const char *code = strcmp(preset, "low") == 0      ? "01"
                         : strcmp(preset, "medium") == 0 ? "02"
                         : strcmp(preset, "high") == 0   ? "03"
                         : strcmp(preset, "turbo") == 0  ? "05"
                         : strcmp(preset, "sleep") == 0  ? "06"
                                                         : nullptr;
      if (code != nullptr)
        this->parent_->send_attrs(std::string(R"({"A04":")") + code + R"("})");
    }
  }
}
#endif

#ifdef USE_SWITCH
void WinixPlasmawaveSwitch::write_state(bool state) {
  this->parent_->send_attrs(state ? R"({"A07":"1"})" : R"({"A07":"0"})");
}
#endif

}  // namespace esphome::winix_bridge
