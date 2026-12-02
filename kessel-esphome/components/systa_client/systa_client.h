#pragma once
// SystaComfort II ueber UDP 7260 lesen (Nachbau der systa-bridge). Nur Lesebefehle.
#include <array>
#include <deque>
#include <map>
#include <string>
#include <vector>
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/time/real_time_clock.h"

namespace esphome {
namespace systa_client {

// Persistenter Zustand (wie state.json der Bridge)
struct SavedState {
  int32_t day;            // JJJJMMTT des Tagesbeginns (Tagesgewinn)
  float start_total;      // Gesamtgewinn bei Tagesbeginn (kWh)
  int32_t max_day;        // JJJJMMTT fuer Kollektor-Maximum
  float kollektor_max;    // °C
} __attribute__((packed));

class SystaClient : public Component {
 public:
  void set_host(const std::string &h) { host_ = h; }
  void set_port(uint16_t p) { port_ = p; }
  void set_password(const std::string &p) { pass_ = p; }
  void set_intervals(uint32_t keepalive, uint32_t param, uint32_t solar) {
    keepalive_ = keepalive; param_iv_ = param; solar_iv_ = solar;
  }
  void set_time(time::RealTimeClock *t) { time_ = t; }
  void add_sensor(const std::string &k, sensor::Sensor *s) { sensors_[k] = s; }
  void add_text(const std::string &k, text_sensor::TextSensor *s) { texts_[k] = s; }
  void add_binary(const std::string &k, binary_sensor::BinarySensor *s) { binaries_[k] = s; }

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

 protected:
  bool open_socket_();
  std::vector<uint8_t> build_(const char *hex);
  void queue_(const char *hex) { queue_tx_.push_back(build_(hex)); }
  void send_pkt_(const std::vector<uint8_t> &pkt);
  void send_next_();
  void send_param_();
  void param_done_(int i);
  void handle_packet_(const uint8_t *pkt, size_t len);
  void handle_monitor_(uint8_t dev, uint8_t blk, const uint8_t *d, size_t n);
  void handle_param_(const uint8_t *body, size_t n);
  void pub_(const char *key, float v);
  void pub_text_(const char *key, const std::string &v);
  void pub_bin_(const char *key, bool v);
  int32_t today_();
  float day_gain_(float total);
  float collector_day_max_(float tsa);

  std::string host_;
  uint16_t port_{7260};
  std::string pass_{"1234"};
  uint32_t keepalive_{30000}, param_iv_{3600000}, solar_iv_{300000};
  time::RealTimeClock *time_{nullptr};

  std::map<std::string, sensor::Sensor *> sensors_;
  std::map<std::string, text_sensor::TextSensor *> texts_;
  std::map<std::string, binary_sensor::BinarySensor *> binaries_;

  int sock_{-1};
  uint32_t dest_ip_{0};
  std::deque<std::vector<uint8_t>> queue_tx_;
  uint32_t next_tx_{0};
  uint32_t last_start_{0}, last_param_{0}, last_solar_{0};
  bool first_{true};
  uint32_t last_data_{0};
  bool online_{false};
  uint32_t packets_{0}, rate_n0_{0}, rate_t0_{0}, diag_t0_{0};
  // Speicher-Leseanfragen einzeln mit Wiederholung (Bit i = Anfrage i offen; 0-3 Comfort, 4 Solar)
  uint8_t pend_{0};
  int8_t outst_{-1};
  uint32_t outst_t_{0};
  uint8_t tries_[5]{};
  std::array<int16_t, 0x0420> mem_;  // Speicherabbild Systa (-1 = unbekannt)

  ESPPreferenceObject pref_;
  SavedState st_{0, 0.0f, 0, 0.0f};
};

}  // namespace systa_client
}  // namespace esphome
