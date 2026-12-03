#include "kessel_sniffer.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

#include <cmath>
#include <cstring>
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_mac.h"
#include "esp_event.h"
#include "esp_eth.h"
#if __has_include("esp_eth_mac_spi.h")
#include "esp_eth_mac_spi.h"
#endif
#if __has_include("esp_eth_mac_w5500.h")
#include "esp_eth_mac_w5500.h"
#endif
#if __has_include("esp_eth_phy_w5500.h")
#include "esp_eth_phy_w5500.h"
#endif

namespace esphome {
namespace kessel_sniffer {

static const char *const TAG = "kessel_sniffer";

static inline uint16_t be16(const uint8_t *p) { return (uint16_t(p[0]) << 8) | p[1]; }

// Rohdaten-Eingang des Ethernet-Treibers: jedes empfangene Frame landet hier.
// Es gibt KEIN Netzwerk-Interface (kein IP-Stack) -> der W5500 sendet nie etwas.
static esp_err_t eth_input(esp_eth_handle_t, uint8_t *buf, uint32_t len, void *priv) {
  static_cast<KesselSniffer *>(priv)->on_frame(buf, len);
  free(buf);
  return ESP_OK;
}

static void eth_event(void *arg, esp_event_base_t, int32_t id, void *) {
  auto *self = static_cast<KesselSniffer *>(arg);
  if (id == ETHERNET_EVENT_CONNECTED) self->link_ = true;
  else if (id == ETHERNET_EVENT_DISCONNECTED) self->link_ = false;
}

void KesselSniffer::setup() {
  esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, eth_event, this);
  spi_bus_config_t bus{};
  bus.mosi_io_num = mosi_;
  bus.miso_io_num = miso_;
  bus.sclk_io_num = clk_;
  bus.quadwp_io_num = -1;
  bus.quadhd_io_num = -1;
  esp_err_t err = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "SPI-Bus: %s", esp_err_to_name(err));
    this->status_set_error();
    return;
  }
  err = gpio_install_isr_service(0);
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    ESP_LOGE(TAG, "GPIO-ISR: %s", esp_err_to_name(err));
    this->status_set_error();
    return;
  }

  spi_device_interface_config_t dev{};
  dev.mode = 0;
  dev.clock_speed_hz = 20 * 1000 * 1000;
  dev.queue_size = 20;
  dev.spics_io_num = cs_;

  eth_w5500_config_t w5500 = ETH_W5500_DEFAULT_CONFIG(SPI2_HOST, &dev);
  w5500.int_gpio_num = irq_;
  eth_mac_config_t mac_cfg = ETH_MAC_DEFAULT_CONFIG();
  eth_phy_config_t phy_cfg = ETH_PHY_DEFAULT_CONFIG();
  phy_cfg.reset_gpio_num = rst_;

  esp_eth_mac_t *mac = esp_eth_mac_new_w5500(&w5500, &mac_cfg);
  esp_eth_phy_t *phy = esp_eth_phy_new_w5500(&phy_cfg);
  esp_eth_config_t cfg = ETH_DEFAULT_CONFIG(mac, phy);
  err = esp_eth_driver_install(&cfg, &eth_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "W5500 nicht gefunden (Pins?): %s", esp_err_to_name(err));
    this->status_set_error();
    return;
  }
  uint8_t addr[6];
  esp_read_mac(addr, ESP_MAC_ETH);
  esp_eth_ioctl(eth_, ETH_CMD_S_MAC_ADDR, addr);
  esp_eth_update_input_path(eth_, eth_input, this);
  bool on = true;
  err = esp_eth_ioctl(eth_, ETH_CMD_S_PROMISCUOUS, &on);
  if (err != ESP_OK)
    ESP_LOGW(TAG, "Promiscuous-Modus: %s", esp_err_to_name(err));
  err = esp_eth_start(eth_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Start: %s", esp_err_to_name(err));
    this->status_set_error();
    return;
  }
  ok_ = true;
  rate_t0_ = millis();
  resp_t_ = rate_t0_;
  ESP_LOGI(TAG, "W5500 laeuft passiv (promiscuous), Modbus-Port %u", port_);
}

void KesselSniffer::on_frame(const uint8_t *f, uint32_t len) {
  frames_++;
  if (len < 14) return;
  uint32_t off = 12;
  uint16_t type = be16(f + off);
  if (type == 0x8100 && len >= 18) {  // VLAN-Tag
    off += 4;
    type = be16(f + off);
  }
  off += 2;
  if (type != 0x0800 || len < off + 20) return;  // nur IPv4
  const uint8_t *ip = f + off;
  uint32_t ihl = (ip[0] & 0x0F) * 4;
  if ((ip[0] >> 4) != 4 || ip[9] != 6 || ihl < 20) return;  // nur TCP
  uint32_t ip_len = be16(ip + 2);
  if (off + ip_len > len) ip_len = len - off;  // Ethernet-Padding/abgeschnitten
  if (ip_len < ihl + 20) return;
  const uint8_t *tcp = ip + ihl;
  uint16_t sport = be16(tcp), dport = be16(tcp + 2);
  uint32_t thl = (tcp[12] >> 4) * 4;
  if (thl < 20 || ihl + thl > ip_len) return;
  uint32_t plen = ip_len - ihl - thl;
  if (plen == 0) return;
  if (dport == port_) parse_modbus_(tcp + thl, plen, true);
  else if (sport == port_) parse_modbus_(tcp + thl, plen, false);
}

// Modbus-TCP (MBAP + PDU). Ein Segment kann mehrere ADUs enthalten.
void KesselSniffer::parse_modbus_(const uint8_t *p, uint32_t n, bool to_server) {
  while (n >= 8) {
    uint16_t tid = be16(p), proto = be16(p + 2), mlen = be16(p + 4);
    if (proto != 0 || mlen < 2 || 6u + mlen > n) return;
    const uint8_t *pdu = p + 7;
    uint32_t pn = mlen - 1;
    uint8_t fc = pdu[0];
    portENTER_CRITICAL(&mux_);
    if (to_server) {
      if ((fc == 3 || fc == 4) && pn >= 5) {
        Pending &q = pending_[pend_next_];
        pend_next_ = (pend_next_ + 1) % pending_.size();
        q = {tid, be16(pdu + 1), be16(pdu + 3), true};
      } else if (fc == 16 && pn >= 6) {  // vom Regler geschriebene Werte
        uint16_t start = be16(pdu + 1), cnt = be16(pdu + 3);
        uint8_t bc = pdu[5];
        for (uint16_t i = 0; i < cnt && 6u + 2 * i + 1 < pn && 2 * i + 1 < bc; i++) {
          uint16_t r = start + i;
          if (r < NREG) { regs_[r] = be16(pdu + 6 + 2 * i); valid_[r] = true; written_[r] = true; dirty_ = true; }
        }
      } else if (fc == 6 && pn >= 5) {
        uint16_t r = be16(pdu + 1);
        if (r < NREG) { regs_[r] = be16(pdu + 3); valid_[r] = true; written_[r] = true; dirty_ = true; }
      }
    } else if ((fc == 3 || fc == 4) && pn >= 2) {
      for (auto &q : pending_) {
        if (!q.used || q.tid != tid) continue;
        q.used = false;
        uint8_t bc = pdu[1];
        for (uint16_t i = 0; i < q.count && 2u + 2 * i + 1 < pn && 2 * i + 1 < bc; i++) {
          uint16_t r = q.start + i;
          if (r < NREG) { regs_[r] = be16(pdu + 2 + 2 * i); valid_[r] = true; }
        }
        dirty_ = true;
        responses_++;
        break;
      }
    }
    portEXIT_CRITICAL(&mux_);
    p += 6 + mlen;
    n -= 6 + mlen;
  }
}

const char *KesselSniffer::status_text_for_(uint16_t c) {
  switch (c) {
    case 0: return "Aus";
    case 1: return "Start";
    case 2: return "Zündung";
    case 3: return "Softstart";
    case 4: return "Leistungsbrand";
    case 5: return "Nachlauf";
    case 6: return "Aus";
    case 7: return "Saugen";
    case 8: return "Asche";
    case 9: return "Pellets";
    case 11: return "Störung";
    case 99: return "Aus";
    default: return nullptr;
  }
}

void KesselSniffer::loop() {
  uint32_t now = millis();
  if (now - diag_t0_ >= 30000) {
    diag_t0_ = now;
    ESP_LOGI(TAG, "W5500 %s, LAN-Link %s, Frames %u, Modbus-Antworten %u", ok_ ? "ok" : "FEHLER",
             link_ ? "an" : "aus", (unsigned) frames_.load(), (unsigned) responses_.load());
  }
  if (!ok_) return;
  // Kessel antwortet nicht mehr (z. B. ausgeschaltet): Werte nicht stehen lassen
  uint32_t rn = responses_.load();
  if (rn != resp_n_) {
    resp_n_ = rn;
    resp_t_ = now;
    if (stale_) {
      stale_ = false;
      ESP_LOGI(TAG, "Kessel antwortet wieder");
    }
  } else if (!stale_ && now - resp_t_ > 60000) {
    stale_ = true;
    ESP_LOGW(TAG, "Seit 60 s keine Modbus-Antwort vom Kessel");
    for (auto &rs : sensors_) {
      rs.last = INT32_MIN;  // nach Wiederkehr neu senden
      rs.s->publish_state(NAN);
    }
    if (status_text_ != nullptr) {
      last_status_ = INT32_MIN;
      status_text_->publish_state("Keine Verbindung");
    }
  }
  if (rate_ != nullptr && now - rate_t0_ >= 60000) {
    uint32_t r = responses_.load();
    rate_->publish_state(r - rate_n0_);
    rate_n0_ = r;
    rate_t0_ = now;
  }
  std::array<uint16_t, NREG> regs;
  std::array<bool, NREG> valid, written;
  portENTER_CRITICAL(&mux_);
  bool d = dirty_;
  dirty_ = false;
  if (d) { regs = regs_; valid = valid_; written = written_; }
  portEXIT_CRITICAL(&mux_);
  if (!d || stale_) return;

  // Rohdaten aller Register (hoechstens alle 10 s), '*' = vom Regler geschrieben
  if (dump_ != nullptr && now - dump_t0_ >= 10000) {
    dump_t0_ = now;
    std::string out;
    char b[24];
    for (int r = 0; r < NREG; r++) {
      if (!valid[r]) continue;
      snprintf(b, sizeof(b), "%s%d%s=%u", out.empty() ? "" : " ", r, written[r] ? "*" : "", regs[r]);
      out += b;
    }
    if (out != dump_->state) dump_->publish_state(out);
  }

  for (auto &rs : sensors_) {
    if (rs.reg >= NREG || !valid[rs.reg]) continue;
    int32_t raw = int16_t(regs[rs.reg]);
    if (raw == rs.last) continue;
    rs.last = raw;
    rs.s->publish_state(raw / rs.div);
  }
  if (status_text_ != nullptr && valid[24] && int32_t(regs[24]) != last_status_) {
    last_status_ = regs[24];
    const char *t = status_text_for_(regs[24]);
    status_text_->publish_state(t ? std::string(t) : "Code " + std::to_string(regs[24]));
  }
}

void KesselSniffer::dump_config() {
  ESP_LOGCONFIG(TAG, "Kessel-Modbus-Mitleser (W5500, passiv)");
  ESP_LOGCONFIG(TAG, "  SPI CLK %d MOSI %d MISO %d CS %d INT %d RST %d", clk_, mosi_, miso_, cs_, irq_, rst_);
  ESP_LOGCONFIG(TAG, "  Modbus-Port %u, Status: %s", port_, ok_ ? "laeuft" : "FEHLER");
}

}  // namespace kessel_sniffer
}  // namespace esphome
