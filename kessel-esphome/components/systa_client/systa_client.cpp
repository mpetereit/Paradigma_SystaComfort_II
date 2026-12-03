// SystaComfort II ueber UDP 7260 lesen – Nachbau der systa-bridge (systa_bridge.py).
// NUR LESEND: 16, 17, 1c 0c 18, 14 (Monitoring), 1c 0c 03 <adr> <n> und 1c 24 02 (Speicher lesen).
#include "systa_client.h"
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/components/network/util.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"

namespace esphome {
namespace systa_client {

static const char *const TAG = "systa";
static const int16_t SENSOR_NA = -300;  // 0xFED4 = -30,0 °C = Fuehler nicht angeschlossen

// Monitoring-Startsequenz (wie SystaService) und Speicher-Lesebefehle (wie "Alles Auslesen")
static const char *const START_SEQUENCE[] = {"16", "17", "1c0c18", "14"};
// 0-3: Comfort-Speicherbereiche (Adresse wie in der Antwort), 4: Solar-Parameter
static const char *const PARAM_READS[5] = {"1c0c0300022a", "1c0c0301882a", "1c0c03030e09", "1c0c0303f70f",
                                           "1c2402"};
static const uint16_t PARAM_ADDR[4] = {0x0002, 0x0188, 0x030E, 0x03F7};
static const uint32_t PARAM_TIMEOUT_MS = 2000;
static const uint8_t PARAM_MAX_TRIES = 5;

struct Field { uint8_t off; const char *key; bool temp; float div; };
// fc 29 0c 01 (big endian)
static const Field COMFORT_1[] = {
    {4, "aussentemperatur", true, 10}, {6, "warmwasser", true, 10}, {8, "kessel_vorlauf", true, 10},
    {10, "kessel_ruecklauf", true, 10}, {12, "hk1_raum", true, 10}, {14, "hk2_raum", true, 10},
    {16, "hk1_vorlauf", true, 10}, {18, "hk2_vorlauf", true, 10}, {20, "hk1_ruecklauf", true, 10},
    {22, "hk2_ruecklauf", true, 10}, {24, "puffer_oben", true, 10}, {26, "puffer_unten", true, 10},
    {28, "zirkulation", true, 10},
};
// fc 29 0c 02 (big endian)
static const Field COMFORT_2[] = {
    {0, "hk1_raum_soll", true, 10}, {2, "hk2_raum_soll", true, 10}, {4, "hk1_vorlauf_soll", true, 10},
    {6, "hk2_vorlauf_soll", true, 10}, {8, "warmwasser_soll", true, 10}, {10, "puffer_soll", true, 10},
    {28, "kesselpumpe", false, 1}, {30, "hk1_pumpe", false, 1}, {32, "hk2_pumpe", false, 1},
};
// fc 3e 24 01 (little endian)
static const Field SOLAR_1[] = {
    {0, "solar_kollektor", true, 10}, {2, "solar_speicher_oben", true, 10}, {4, "solar_vorlauf", true, 10},
    {6, "solar_aussen", true, 10}, {10, "solar_ruecklauf", true, 10},
};
struct Param { uint16_t addr; const char *key; };
static const Param COMFORT_PARAMS[] = {
    {0x0005, "einst_hk1_raum_normal"}, {0x0007, "einst_hk1_raum_komfort"}, {0x0009, "einst_hk1_raum_absenken"},
    {0x0010, "einst_hk1_fusspunkt"}, {0x0012, "einst_hk1_steilheit"}, {0x0015, "einst_hk1_max_vorlauf"},
    {0x018B, "einst_hk2_raum_normal"}, {0x018D, "einst_hk2_raum_komfort"}, {0x018F, "einst_hk2_raum_absenken"},
    {0x0196, "einst_hk2_fusspunkt"}, {0x0198, "einst_hk2_steilheit"}, {0x019B, "einst_hk2_max_vorlauf"},
    {0x030E, "einst_ww_soll"}, {0x0310, "einst_ww_komfort"}, {0x03F9, "einst_puffer_max"},
};

static const char *status_hk1_text(uint8_t c) {
  switch (c) {
    case 0x08: return "Vorhaltezeit";
    case 0x09: return "Heizbetrieb";
    case 0x0A: return "Komfortbetrieb";
    case 0x0B: return "Absenkbetrieb";
    default: return nullptr;
  }
}
static const char *status_solar_text(uint8_t c) {
  switch (c) {
    case 0x01: return "Frostschutz";
    case 0x02: return "Anschieben";
    case 0x03: return "Einschaltverzögerung";
    case 0x04: return "Solaranlage erwärmt Speicher";
    default: return nullptr;
  }
}
// Kessel-Stoercodes (OekoFEN Pellematic = Paradigma Peleo), wie in der Bridge
static const char *stoerung_text(uint16_t c) {
  switch (c) {
    case 5013: return "Unterdruckdose";
    case 5014: case 5015: return "Analogeingang 1";
    case 5016: case 5017: return "Analogeingang 2";
    case 5018: return "Motor Turbine";
    case 5019: return "Zündung";
    case 5020: return "Motor Aschebox";
    case 5021: return "Vorrat leer";
    case 5022: return "Magnetventil";
    case 5023: return "Motor Reinigung";
    case 5024: return "Saugzug";
    case 5025: return "Umwälzpumpe";
    case 5026: return "Austragung 1";
    case 5027: return "Austragung 2";
    case 5028: return "Saugturbine";
    case 5029: return "Stokerschnecke";
    case 5030: return "Verbrennungsluft";
    case 5032: return "Not-Aus";
    case 5033: return "STB ausgelöst";
    case 5034: return "Zündfehler";
    case 5036: return "Flammüberwachung";
    case 5038: return "Rückbrand offen";
    case 5039: return "Rückbrand zu";
    case 5040: return "Rückbrand Endsch.";
    case 5041: return "Unterdruck fehlt";
    case 5042: return "Unterdruck hoch";
    case 5043: return "Saugsystem";
    default: return nullptr;
  }
}

static std::string fmt_(const char *f, ...) __attribute__((format(printf, 1, 2)));
static std::string fmt_(const char *f, ...) {
  char b[64];
  va_list a;
  va_start(a, f);
  vsnprintf(b, sizeof(b), f, a);
  va_end(a);
  return b;
}

static inline int16_t be16(const uint8_t *p) { return (int16_t) ((p[0] << 8) | p[1]); }
static inline int16_t le16(const uint8_t *p) { return (int16_t) ((p[1] << 8) | p[0]); }
static inline uint16_t ube16(const uint8_t *p) { return (uint16_t) ((p[0] << 8) | p[1]); }
static inline uint16_t ule16(const uint8_t *p) { return (uint16_t) ((p[1] << 8) | p[0]); }
static inline uint32_t ube32(const uint8_t *p) {
  return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | p[3];
}
static inline uint32_t ule32(const uint8_t *p) {
  return ((uint32_t) p[3] << 24) | ((uint32_t) p[2] << 16) | ((uint32_t) p[1] << 8) | p[0];
}

void SystaClient::setup() {
  mem_.fill(-1);
  pref_ = global_preferences->make_preference<SavedState>(fnv1_hash("systa_client_state_v1"), true);
  if (!pref_.load(&st_))
    st_ = SavedState{0, 0.0f, 0, 0.0f};
  dest_ip_ = inet_addr(host_.c_str());
  pub_bin_("verbunden", false);
}

bool SystaClient::open_socket_() {
  sock_ = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
  if (sock_ < 0) {
    ESP_LOGW(TAG, "UDP-Socket konnte nicht angelegt werden");
    return false;
  }
  struct sockaddr_in local {};
  local.sin_family = AF_INET;
  local.sin_addr.s_addr = htonl(INADDR_ANY);
  local.sin_port = 0;
  if (lwip_bind(sock_, (struct sockaddr *) &local, sizeof(local)) < 0) {
    ESP_LOGW(TAG, "bind fehlgeschlagen");
    lwip_close(sock_);
    sock_ = -1;
    return false;
  }
  int flags = lwip_fcntl(sock_, F_GETFL, 0);
  lwip_fcntl(sock_, F_SETFL, flags | O_NONBLOCK);
  ESP_LOGI(TAG, "UDP-Socket offen, Ziel %s:%u", host_.c_str(), port_);
  return true;
}

std::vector<uint8_t> SystaClient::build_(const char *hex) {
  std::vector<uint8_t> body;
  body.push_back(0);  // Laenge
  for (size_t i = 0; hex[i] && hex[i + 1]; i += 2) {
    char b[3] = {hex[i], hex[i + 1], 0};
    body.push_back((uint8_t) strtoul(b, nullptr, 16));
  }
  body[0] = body.size() - 1;
  uint8_t sum = 0x0A;
  for (auto b : body) sum += b;
  body.push_back((uint8_t) (0 - sum));
  std::vector<uint8_t> pkt(pass_.begin(), pass_.end());
  pkt.push_back('\n');
  pkt.insert(pkt.end(), body.begin(), body.end());
  return pkt;
}

void SystaClient::send_pkt_(const std::vector<uint8_t> &pkt) {
  struct sockaddr_in to {};
  to.sin_family = AF_INET;
  to.sin_port = htons(port_);
  to.sin_addr.s_addr = dest_ip_;
  lwip_sendto(sock_, pkt.data(), pkt.size(), 0, (struct sockaddr *) &to, sizeof(to));
  next_tx_ = millis() + 500;  // Abstand zwischen Befehlen wie SystaService/Bridge
}

// Monitoring-Befehle (Startsequenz) der Reihe nach
void SystaClient::send_next_() {
  if (queue_tx_.empty() || millis() < next_tx_)
    return;
  send_pkt_(queue_tx_.front());
  queue_tx_.pop_front();
}

// Speicher-Leseanfragen: immer nur eine offen, auf Antwort warten, sonst wiederholen
void SystaClient::send_param_() {
  if (outst_ >= 0) {
    if (millis() - outst_t_ < PARAM_TIMEOUT_MS)
      return;
    ESP_LOGD(TAG, "Keine Antwort auf Leseanfrage %d", outst_);
    outst_ = -1;
  }
  if (pend_ == 0 || !queue_tx_.empty() || millis() < next_tx_)
    return;
  for (int i = 0; i < 5; i++) {
    if (!(pend_ & (1 << i)))
      continue;
    if (tries_[i] >= PARAM_MAX_TRIES) {
      ESP_LOGW(TAG, "Leseanfrage %s: nach %u Versuchen keine Antwort", PARAM_READS[i], PARAM_MAX_TRIES);
      pend_ &= ~(1 << i);
      continue;
    }
    tries_[i]++;
    send_pkt_(build_(PARAM_READS[i]));
    outst_ = i;
    outst_t_ = millis();
    return;
  }
}

void SystaClient::loop() {
  if (!network::is_connected())
    return;
  if (sock_ < 0 && !open_socket_())
    return;
  const uint32_t now = millis();
  if (first_) {
    first_ = false;
    last_param_ = now - param_iv_ + 20000;  // Einstellungen 20 s nach Start
    last_solar_ = now - solar_iv_ + 20000;
    last_start_ = now - keepalive_;
    rate_t0_ = diag_t0_ = now;
    last_data_ = now;
  }
  if (now - last_start_ >= keepalive_) {
    for (auto *c : START_SEQUENCE) queue_(c);
    last_start_ = now;
  }
  if (param_iv_ > 0 && now - last_param_ >= param_iv_) {
    for (int i = 0; i < 4; i++) tries_[i] = 0;
    pend_ |= 0x0F;
    last_param_ = now;
  }
  if (solar_iv_ > 0 && now - last_solar_ >= solar_iv_) {
    tries_[4] = 0;
    pend_ |= 0x10;
    last_solar_ = now;
  }
  send_next_();
  send_param_();

  uint8_t buf[600];
  for (int i = 0; i < 8; i++) {
    struct sockaddr_in from {};
    socklen_t fl = sizeof(from);
    int n = lwip_recvfrom(sock_, buf, sizeof(buf), 0, (struct sockaddr *) &from, &fl);
    if (n <= 0)
      break;
    if (from.sin_addr.s_addr != dest_ip_)
      continue;
    handle_packet_(buf, n);
  }

  if (online_ && millis() - last_data_ > 120000) {
    ESP_LOGW(TAG, "Seit 120 s keine Daten von der Systa");
    online_ = false;
    pub_bin_("verbunden", false);
  }
  if (now - rate_t0_ >= 60000) {
    uint32_t n = packets_ - rate_n0_;
    pub_("pakete_pro_minute", n * 60000.0f / (now - rate_t0_));
    rate_n0_ = packets_;
    rate_t0_ = now;
  }
  if (now - diag_t0_ >= 60000) {
    diag_t0_ = now;
    ESP_LOGI(TAG, "Systa %s, Monitoring-Pakete gesamt %u", online_ ? "verbunden" : "KEINE DATEN", (unsigned) packets_);
  }
}

void SystaClient::handle_packet_(const uint8_t *pkt, size_t len) {
  if (len < 8)
    return;
  const uint8_t *f = pkt + 4;  // 4 Byte Zeitstempel
  size_t fl = len - 4;
  uint8_t typ = f[0], ln = f[1];
  if ((size_t) ln + 3 > fl)
    return;
  uint8_t s1 = 0, s2 = 0;
  for (size_t i = 0; i < (size_t) ln + 3; i++) s1 += f[i];
  for (size_t i = 1; i < (size_t) ln + 3; i++) s2 += f[i];
  if (s1 != 0 && s2 != 0) {
    ESP_LOGD(TAG, "Pruefsumme falsch (Typ %02x, Len %u)", typ, ln);
    return;
  }
  const uint8_t *body = f + 2;
  if (typ == 0xFD && ln >= 2) {
    ESP_LOGD(TAG, "Antwort fd: Geraet %02x Befehl %02x, %u Byte", body[0], body[1], ln);
    handle_param_(body, ln);
    return;
  }
  if (typ != 0xFC || ln < 2) {
    ESP_LOGV(TAG, "Paket Typ %02x, %u Byte", typ, ln);
    return;
  }
  packets_++;
  last_data_ = millis();
  if (!online_) {
    ESP_LOGI(TAG, "Daten von der Systa kommen");
    online_ = true;
    pub_bin_("verbunden", true);
  }
  handle_monitor_(body[0], body[1], body + 2, ln - 2);
}

void SystaClient::handle_monitor_(uint8_t dev, uint8_t blk, const uint8_t *d, size_t n) {
  if (dev == 0x0C && blk == 0x01) {
    for (auto &fd : COMFORT_1) {
      if (fd.off + 2u > n) continue;
      int16_t raw = be16(d + fd.off);
      if (fd.temp && raw == SENSOR_NA) continue;
      pub_(fd.key, raw / fd.div);
    }
    if (n > 30) pub_bin_("kessel_anforderung", d[30] & 0x01);
    if (n > 32) {
      const char *t = status_hk1_text(d[32]);
      pub_text_("status_hk1", t ? t : fmt_("Code %u", (unsigned) d[32]));
    }
  } else if (dev == 0x0C && blk == 0x02) {
    for (auto &fd : COMFORT_2) {
      if (fd.off + 2u > n) continue;
      int16_t raw = be16(d + fd.off);
      if (fd.temp && raw == SENSOR_NA) continue;
      pub_(fd.key, raw / fd.div);
    }
    if (n >= 22) {
      pub_("kessel_betriebsstunden", ube32(d + 14));
      pub_("kessel_starts", ube32(d + 18));
    }
    if (n > 13) pub_bin_("kesselpumpe_aktiv", d[13] & 0x04);
    if (n >= 24) {
      uint16_t code = ube16(d + 22);  // 0xFFFF = keine Stoerung
      if (code == 0xFFFF) {
        pub_text_("kessel_stoerung", "keine");
      } else if (code == 0) {
        // beobachtet 03.12.2026, solange der Kessel ausgeschaltet war (keine Modbus-Verbindung)
        pub_text_("kessel_stoerung", "Kessel nicht erreichbar (Code 0)");
      } else {
        const char *t = stoerung_text(code);
        pub_text_("kessel_stoerung", t ? fmt_("%u %s", (unsigned) code, t) : fmt_("Code %u", (unsigned) code));
      }
    }
  } else if (dev == 0x24 && blk == 0x01) {
    for (auto &fd : SOLAR_1) {
      if (fd.off + 2u > n) continue;
      int16_t raw = le16(d + fd.off);
      if (fd.temp && raw == SENSOR_NA) continue;
      pub_(fd.key, raw / fd.div);
    }
    if (n >= 2) {
      int16_t tsa = le16(d);
      if (tsa != SENSOR_NA && tsa > -500 && tsa < 2500) {
        float m = collector_day_max_(tsa / 10.0f);
        if (!std::isnan(m)) pub_("solar_kollektor_max_heute", m);
      }
    }
    if (n > 17) {
      pub_("solar_volumenstrom", ule16(d + 12) / 10.0f);
      const char *t = status_solar_text(d[17]);
      pub_text_("status_solar", t ? t : fmt_("Code %u", (unsigned) d[17]));
      pub_("solarpumpe_drehzahl", d[14]);
    }
  } else if (dev == 0x0B && blk == 0x01 && n >= 20) {
    // Kurzfassung der Solardaten (big endian); Leistung nur hier
    pub_("solar_leistung", ube16(d + 18) / 10.0f);
  }
}

void SystaClient::handle_param_(const uint8_t *body, size_t n) {
  uint8_t dev = body[0], cmd = body[1];
  if (dev == 0x0C && cmd == 0x03 && n >= 5) {
    uint16_t addr = (body[2] << 8) | body[3];
    uint8_t cnt = body[4];
    for (int i = 0; i < 4; i++)
      if (PARAM_ADDR[i] == addr) param_done_(i);
    for (size_t i = 0; i < cnt && 5 + i < n; i++)
      if (addr + i < mem_.size()) mem_[addr + i] = body[5 + i];
    for (auto &p : COMFORT_PARAMS) {
      if (p.addr < addr || p.addr >= addr + cnt || p.addr + 1u >= mem_.size()) continue;
      if (mem_[p.addr] < 0 || mem_[p.addr + 1] < 0) continue;
      uint16_t raw = ((uint16_t) mem_[p.addr] << 8) | (uint16_t) mem_[p.addr + 1];
      pub_(p.key, raw / 10.0f);
    }
  } else if (dev == 0x24 && cmd == 0x02) {
    param_done_(4);
    const uint8_t *d = body + 2;
    size_t dn = n - 2;
    if (dn >= 12) {
      pub_("einst_solar_ww_soll", ule16(d + 8) * 0.1f);
      pub_("einst_solar_speicher_max", ule16(d + 10) * 0.1f);
    }
    if (dn >= 44) pub_("solar_pumpe_laufzeit", ule32(d + 40) / 3600.0f);
    if (dn >= 60) {
      float total = ule32(d + 56) / 10.0f;
      pub_("solar_gesamtgewinn", total);
      float g = day_gain_(total);
      if (!std::isnan(g)) pub_("solar_tagesgewinn", g);
    }
    if (dn >= 64) pub_("solar_stagnation", ule32(d + 60) / 60.0f);
  }
}

void SystaClient::param_done_(int i) {
  pend_ &= ~(1 << i);
  if (tries_[i] > 1)
    ESP_LOGD(TAG, "Leseanfrage %s beantwortet (Versuch %u)", PARAM_READS[i], tries_[i]);
  if (outst_ == i)
    outst_ = -1;
}

int32_t SystaClient::today_() {
  if (time_ == nullptr) return 0;
  auto t = time_->now();
  if (!t.is_valid()) return 0;
  return t.year * 10000 + t.month * 100 + t.day_of_month;
}

// Tagesgewinn = Gesamtzaehler - Stand beim ersten Wert des (lokalen) Tages
float SystaClient::day_gain_(float total) {
  int32_t today = today_();
  if (today == 0) return NAN;
  if (st_.day != today || total < st_.start_total) {
    st_.day = today;
    st_.start_total = total;
    pref_.save(&st_);
  }
  float g = total - st_.start_total;
  return g < 0 ? 0 : roundf(g * 10) / 10;
}

// Kollektor-Maximum seit Mitternacht
float SystaClient::collector_day_max_(float tsa) {
  int32_t today = today_();
  if (today == 0) return NAN;
  if (st_.max_day != today) {
    st_.max_day = today;
    st_.kollektor_max = tsa;
    pref_.save(&st_);
  } else if (tsa > st_.kollektor_max) {
    st_.kollektor_max = tsa;
    pref_.save(&st_);
  }
  return st_.kollektor_max;
}

void SystaClient::pub_(const char *key, float v) {
  auto it = sensors_.find(key);
  if (it != sensors_.end()) it->second->publish_state(v);
}
void SystaClient::pub_text_(const char *key, const std::string &v) {
  auto it = texts_.find(key);
  if (it != texts_.end() && (!it->second->has_state() || it->second->state != v)) it->second->publish_state(v);
}
void SystaClient::pub_bin_(const char *key, bool v) {
  auto it = binaries_.find(key);
  if (it != binaries_.end()) it->second->publish_state(v);
}

void SystaClient::dump_config() {
  ESP_LOGCONFIG(TAG, "SystaComfort II (UDP, nur lesend): %s:%u", host_.c_str(), port_);
  ESP_LOGCONFIG(TAG, "  Keepalive %u ms, Parameter %u ms, Solar-Parameter %u ms", (unsigned) keepalive_,
                (unsigned) param_iv_, (unsigned) solar_iv_);
  ESP_LOGCONFIG(TAG, "  %u Sensoren, %u Texte, %u Binaer", (unsigned) sensors_.size(), (unsigned) texts_.size(),
                (unsigned) binaries_.size());
}

}  // namespace systa_client
}  // namespace esphome
