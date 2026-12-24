// BQ25798 sürücüsü. Kaynak: TI SLUSDV2C, bölüm 7.3 ve 7.5.
// 16 bit yazmaçlarda yüksek bayt düşük adrestedir.
#pragma once
#include <cmath>
#include <cstdint>
#include <vector>

#include "model.h"

namespace btc {

struct I2cBus {
  virtual ~I2cBus() {}
  virtual bool read(uint8_t reg, uint8_t* b, size_t n) = 0;
  virtual bool write(uint8_t reg, const uint8_t* b, size_t n) = 0;
};

struct RegVal {
  uint8_t a;
  bool w16;
  uint16_t v;
};

struct BqStatus {
  bool ok = false;
  bool pg = false, vbus = false, ac1 = false, ac2 = false;
  bool wdExpired = false, timerExpired = false, dpm = false, treg = false;
  bool tsCold = false, tsCool = false, tsWarm = false, tsHot = false;
  bool vbatOvp = false, tshut = false;
  int chg = 0;  // CHG_STAT
};

struct BqAdc {
  float vbat = NAN, ibat = NAN, vbus = NAN, ibus = NAN, v1 = NAN, v2 = NAN, vsys = NAN, tb = NAN, td = NAN;
  float ts = NAN;  // TS/REGN oranı
};

class Bq25798 {
 public:
  explicit Bq25798(I2cBus& b) : bus_(b) {}

  // Paket ve ayarlardan yazmaç değerleri. Sıra önemlidir: CELL, sonra VSYSMIN/VREG/ICHG, sonra diğerleri.
  static std::vector<RegVal> encode(const Profile& p, const Config& c, float vcell, float ichg, float iterm);

  // Hepsini yazar, sonra hepsini geri okur. Fark varsa bad yazmacın adresi olur.
  // comm: haberleşme hatası oldu.
  bool apply(const std::vector<RegVal>& r, uint8_t& bad, bool& comm);
  // Yazmadan karşılaştırır.
  bool matches(const std::vector<RegVal>& r, uint8_t& bad, bool& comm);

  // Şarj sürerken: ayarlar yerinde ve EN_CHG hâlâ açık mı?
  bool charging(const std::vector<RegVal>& r, uint8_t& bad, bool& comm);

  bool probe();  // REG48: parça BQ25798 mi?
  bool enableCharge(bool on);
  bool kick(const Config& c);  // Gözetim sayacını sıfırlar
  bool readStatus(BqStatus& s);

  bool startAdc();
  // Çevrim bittiyse okur ve true döner. Tek seferlik çevrim kullanılır: eski değer yeni sanılmaz.
  bool pollAdc(BqAdc& a);

  // Giriş seçimi: "auto", "j1", "j2". src: etkin giriş 0/1/2.
  bool selectSource(const std::string& want, const BqStatus& s, bool clearFault);
  int source() const { return src_; }

  bool rd8(uint8_t r, uint8_t& v) { return bus_.read(r, &v, 1); }
  bool rd16(uint8_t r, uint16_t& v);
  bool wr8(uint8_t r, uint8_t v) { return bus_.write(r, &v, 1); }
  bool wr16(uint8_t r, uint16_t v);

  // Karttaki R9=30,1k ve R10=5,23k bölücüsü ile 103AT NTC. Kopuk veya kısa devrede NaN.
  static float ntcTemp(float ratio);
  static float ntcRatio(float t);  // Test benzetimi için tersi

 private:
  I2cBus& bus_;
  bool adcRun_ = false;
  int src_ = 0;
};

}  // namespace btc
