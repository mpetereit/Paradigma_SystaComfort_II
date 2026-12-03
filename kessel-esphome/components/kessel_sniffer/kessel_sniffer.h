#pragma once
// Passiver Modbus-TCP-Mitleser (W5500 am Spiegel-Port). Sendet nie.
#include <array>
#include <atomic>
#include <vector>
#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "esp_eth.h"

namespace esphome {
namespace kessel_sniffer {

static const int NREG = 64;

struct RegSensor {
  uint16_t reg;
  float div;
  sensor::Sensor *s;
  int32_t last;  // zuletzt gesendeter Rohwert (INT32_MIN = noch nie)
};

class KesselSniffer : public Component {
 public:
  void set_pins(int clk, int mosi, int miso, int cs, int irq, int rst) {
    clk_ = clk; mosi_ = mosi; miso_ = miso; cs_ = cs; irq_ = irq; rst_ = rst;
  }
  void set_port(uint16_t p) { port_ = p; }
  void set_status_text(text_sensor::TextSensor *t) { status_text_ = t; }
  void set_rate_sensor(sensor::Sensor *s) { rate_ = s; }
  void set_dump_text(text_sensor::TextSensor *t) { dump_ = t; }
  void add_register_sensor(uint16_t reg, float div, sensor::Sensor *s) {
    sensors_.push_back({reg, div, s, INT32_MIN});
  }

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  // vom Ethernet-RX-Task aufgerufen
  void on_frame(const uint8_t *buf, uint32_t len);

 protected:
  void parse_modbus_(const uint8_t *p, uint32_t n, bool to_server);
  static const char *status_text_for_(uint16_t code);

  int clk_{-1}, mosi_{-1}, miso_{-1}, cs_{-1}, irq_{-1}, rst_{-1};
  uint16_t port_{502};
  esp_eth_handle_t eth_{nullptr};
  bool ok_{false};

  // gemeinsam mit RX-Task
  portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
  std::array<uint16_t, NREG> regs_{};
  std::array<bool, NREG> valid_{};
  std::array<bool, NREG> written_{};
  bool dirty_{false};
  struct Pending { uint16_t tid; uint16_t start; uint16_t count; bool used; };
  std::array<Pending, 16> pending_{};
  uint8_t pend_next_{0};
  std::atomic<uint32_t> responses_{0};
  std::atomic<uint32_t> frames_{0};

  std::vector<RegSensor> sensors_;
  text_sensor::TextSensor *status_text_{nullptr};
  sensor::Sensor *rate_{nullptr};
  text_sensor::TextSensor *dump_{nullptr};
  uint32_t dump_t0_{0};
  int32_t last_status_{INT32_MIN};
  uint32_t rate_t0_{0};
  uint32_t rate_n0_{0};
  uint32_t diag_t0_{0};
  uint32_t resp_n_{0};       // Antwortzaehler beim letzten loop
  uint32_t resp_t_{0};       // Zeit der letzten Modbus-Antwort
  bool stale_{false};        // > 60 s keine Antwort (Kessel aus / Kabel)

 public:
  std::atomic<bool> link_{false};
};

}  // namespace kessel_sniffer
}  // namespace esphome
