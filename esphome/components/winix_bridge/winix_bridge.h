#pragma once

// winix_bridge - ESPHome port of the WinixMqtt UNO R4 WiFi sketch.
//
// Takes the place of the purifier's OEM WiFi module (I&C WFM60-SFP201) on the
// main MCU's UART:
//
//   MCU -> us : AT*ICT*<CMD>=<args>\r
//   us -> MCU : *ICT*<CMD>:<reply>\r\n          (115200 8N1)
//
// See ../../README.md for wiring and ../../../README.md for the protocol notes.

#include <string>
#include <utility>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"
#include "esphome/components/uart/uart.h"

#ifdef USE_FAN
#include "esphome/components/fan/fan.h"
#endif
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"
#endif
#ifdef USE_BUTTON
#include "esphome/components/button/button.h"
#endif

namespace esphome::winix_bridge {

class WinixFan;

class WinixBridge : public Component, public uart::UARTDevice {
#ifdef USE_SENSOR
  SUB_SENSOR(aqi)                // S08
  SUB_SENSOR(light_level)        // S14
  SUB_SENSOR(filter_age)         // A21 (h)
  SUB_SENSOR(filter_lifetime)    // P01 (h, from A240)
  SUB_SENSOR(filter_remaining)   // 100 - 100 * A21 / P01
  SUB_SENSOR(air_quality_level)  // A05
#endif
#ifdef USE_TEXT_SENSOR
  SUB_TEXT_SENSOR(air_quality)  // S07 -> Good / Fair / Poor
  SUB_TEXT_SENSOR(error_code)   // E01 (A230)
  SUB_TEXT_SENSOR(mode)         // A03 -> Auto / Manual
  SUB_TEXT_SENSOR(fan_speed)    // A04 -> Low / Medium / High / Turbo / Sleep (the real speed, also in auto)
#endif
#ifdef USE_BINARY_SENSOR
  SUB_BINARY_SENSOR(link)  // is the purifier MCU answering us?
#endif
#ifdef USE_SWITCH
  SUB_SWITCH(plasmawave)  // A07
  SUB_SWITCH(oem_wifi)    // hand the UART back to the OEM module
#endif

 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  void set_oem_reset_pin(GPIOPin *pin) { this->oem_reset_pin_ = pin; }
  void set_tx_gpio(int gpio) { this->tx_gpio_ = gpio; }
  void set_default_filter_lifetime(uint32_t hours) { this->default_filter_lifetime_ = hours; }
  void set_module_version(uint32_t version) { this->module_version_ = version; }
#ifdef USE_FAN
  void set_fan(WinixFan *fan) { this->fan_ = fan; }
#endif

  /// Send an attribute change exactly like the cloud does, e.g. {"A04":"03"}.
  void send_attrs(const std::string &json);
  /// Send any raw line to the MCU (debug), e.g. *ICT*AWS_IND:CONNECT OK
  void send_line(const std::string &line) { this->to_mcu_(line); }
  /// Ask the MCU for a full state report (A212).
  void request_state();
  /// Pretend to be a freshly booted OEM module.
  void announce_module();
  /// true: release the OEM module from reset and only listen. false: take over.
  void set_oem(bool on);

  bool is_link_up() const { return this->purifier_up_; }
  bool is_oem_enabled() const { return this->oem_enabled_; }

 protected:
  // Restart detection (same timings as the sketch)
  static constexpr uint32_t POLL_UP_MS = 30000;   // purifier answering: ask for state this often
  static constexpr uint32_t POLL_DOWN_MS = 3000;  // purifier silent: re-handshake this often
  static constexpr uint32_t REPLY_MS = 3000;      // how long to wait for an A210 after asking
  static constexpr uint32_t GLITCH_MS = 1500;     // line quiet this long after junk -> re-handshake
  static constexpr size_t MAX_LINE = 400;
  static constexpr size_t MAX_KV = 24;

  // The MCU only sends A240 (filter lifetime P01, versions) when *it* boots, so keep a copy in flash.
  struct SavedA240 {
    char p01[8];
    char p04[8];
    char v01[8];
    char v02[12];
  };

  void to_mcu_(const std::string &line);
  void after_handshake_();
  void finish_fake_ap_();
  void rehandshake_(const char *why);
  void set_link_(bool up);
  void handle_mcu_line_(const std::string &line);
  void poll_mcu_();
  void supervise_link_();

  const std::string &kv_get_(const char *key) const;
  void kv_set_(const std::string &key, const std::string &value);
  void kv_merge_(const std::string &json);
  void load_a240_();
  void save_a240_();
  void publish_entities_();

  void release_tx_();
  void reattach_tx_();

  GPIOPin *oem_reset_pin_{nullptr};
  int tx_gpio_{-1};
  uint32_t default_filter_lifetime_{6480};
  uint32_t module_version_{7596};
#ifdef USE_FAN
  WinixFan *fan_{nullptr};
#endif

  ESPPreferenceObject pref_;
  std::vector<std::pair<std::string, std::string>> kv_;  // merged A210 / A220 / A230 / A240
  std::string rx_line_;

  bool oem_enabled_{false};
  bool tx_released_{false};
  bool purifier_up_{false};
  bool ap_pending_{false};  // pairing request in progress (long-press WI-FI)
  bool awaiting_{false};    // asked for state and still waiting
  bool glitch_{false};      // junk seen on the MCU TX line (power edge)
  uint32_t awaiting_since_{0};
  uint32_t glitch_ms_{0};
  uint32_t last_poll_ms_{0};

  bool plasma_published_{false};
};

#ifdef USE_FAN
/// On/off plus the same presets the sketch exposed: auto / low / medium / high / turbo / sleep.
class WinixFan : public fan::Fan, public Parented<WinixBridge> {
 public:
  WinixFan() { this->set_supported_preset_modes({"auto", "low", "medium", "high", "turbo", "sleep"}); }

  fan::FanTraits get_traits() override {
    fan::FanTraits traits(false, false, false, 0);
    this->wire_preset_modes_(traits);
    return traits;
  }

  /// State reported by the purifier (A02 / A03 / A04).
  void update_from_mcu(bool on, const char *preset);

 protected:
  void control(const fan::FanCall &call) override;
  bool published_{false};
};
#endif

#ifdef USE_SWITCH
class WinixPlasmawaveSwitch : public switch_::Switch, public Parented<WinixBridge> {
 protected:
  void write_state(bool state) override;
};

class WinixOemWifiSwitch : public switch_::Switch, public Parented<WinixBridge> {
 protected:
  void write_state(bool state) override { this->parent_->set_oem(state); }
};
#endif

#ifdef USE_BUTTON
class WinixRefreshButton : public button::Button, public Parented<WinixBridge> {
 protected:
  void press_action() override { this->parent_->request_state(); }
};
#endif

}  // namespace esphome::winix_bridge
