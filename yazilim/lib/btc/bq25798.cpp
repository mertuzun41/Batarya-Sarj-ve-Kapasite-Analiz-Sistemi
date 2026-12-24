#include "bq25798.h"

namespace btc {

namespace {
// Semitec 103AT-2, kΩ
const float kNtc[][2] = {{-30, 111.3f}, {-20, 67.77f}, {-10, 42.47f}, {0, 27.28f}, {10, 17.96f}, {20, 12.09f}, {25, 10.0f}, {30, 8.313f},
                         {40, 5.827f}, {50, 4.160f}, {60, 3.020f}, {70, 2.228f}, {80, 1.668f}, {90, 1.266f}, {100, 0.973f}};
constexpr int kNtcN = sizeof kNtc / sizeof kNtc[0];
constexpr float kR9 = 30.1f, kR10 = 5.23f;

constexpr uint8_t kReg0F = 0x82;  // EN_AUTO_IBATDIS, EN_TERM. EN_CHG ayrı açılır.
constexpr uint8_t kEnChg = 0x20;
constexpr uint8_t kAdcOneShot = 0xC0;  // ADC_EN, tek seferlik, 15 bit

int mv(float v) { return int(std::lround(v * 1000)); }
}  // namespace

bool Bq25798::rd16(uint8_t r, uint16_t& v) {
  uint8_t b[2];
  if (!bus_.read(r, b, 2)) return false;
  v = uint16_t(b[0] << 8 | b[1]);
  return true;
}
bool Bq25798::wr16(uint8_t r, uint16_t v) {
  uint8_t b[2] = {uint8_t(v >> 8), uint8_t(v)};
  return bus_.write(r, b, 2);
}

std::vector<RegVal> Bq25798::encode(const Profile& p, const Config& c, float vcell, float ichg, float iterm) {
  const int n = p.cells;
  auto u8 = [](int v) { return uint16_t(v & 0xFF); };
  // VREG aşağı yuvarlanır: kayan nokta payı dışında istenenin üstüne çıkmaz.
  int vreg = int(std::floor(vcell * n * 100 + 0.02f));
  auto steps40 = [](float a) { int s = int(std::lround(a * 1000 / 40)); return s < 1 ? 1 : s; };
  std::vector<RegVal> r;
  r.push_back({0x0A, false, u8((n - 1) << 6 | 2 << 4 | (p.vrech / 50 - 1))});
  r.push_back({0x00, false, u8((mv(hw::sysMin(n)) - 2500) / 250)});
  r.push_back({0x01, true, uint16_t(vreg)});
  r.push_back({0x03, true, uint16_t(std::lround(ichg * 100))});
  if (c.in.vindpmMan) r.push_back({0x05, false, u8(int(std::lround(c.in.vindpmV * 10)))});
  r.push_back({0x06, true, uint16_t(std::lround(c.in.iin * 100))});
  r.push_back({0x08, false, u8(p.lowv << 6 | steps40(p.ipre))});
  r.push_back({0x09, false, u8(1 << 5 | steps40(iterm))});  // STOP_WD_CHG=1
  r.push_back({0x0D, false, u8(c.chg.pre << 7 | 0x4B)});
  r.push_back({0x0E, false, u8(c.chg.top << 6 | 7 << 3 | c.chg.tmr << 1 | (c.chg.tmr2x ? 1 : 0))});
  r.push_back({0x10, false, u8(2 << 6 | c.in.ovp << 4 | c.chg.wd)});
  r.push_back({0x11, false, 0x00});  // AUTO_INDET_EN=0: U1 D+/D- boşta
  r.push_back({0x16, false, u8(c.chg.treg << 6 | c.chg.tshut << 4)});
  r.push_back({0x17, false, u8(c.jeita.warmV << 5 | c.jeita.warmI << 3 | c.jeita.coolI << 1)});
  r.push_back({0x18, false, u8(c.jeita.cool << 6 | c.jeita.warm << 4 | 1 << 2)});  // TS_IGNORE=0
  r.push_back({0x2F, false, 0x00});
  r.push_back({0x30, false, 0xC0});  // D+ ve D- ölçülmez
  return r;
}

bool Bq25798::matches(const std::vector<RegVal>& r, uint8_t& bad, bool& comm) {
  comm = false;
  for (auto& x : r) {
    uint16_t v = 0;
    uint8_t b = 0;
    if (x.w16 ? !rd16(x.a, v) : !rd8(x.a, b)) { comm = true; bad = x.a; return false; }
    if (!x.w16) v = b;
    // ILIM_HIZ bölücüsü REG06'yı aşağı çekebilir. Daha düşük giriş sınırı güvenlidir.
    if (x.a == 0x06 ? v > x.v || v < 10 : v != x.v) { bad = x.a; return false; }
  }
  return true;
}

bool Bq25798::apply(const std::vector<RegVal>& r, uint8_t& bad, bool& comm) {
  comm = false;
  // Önce entegrenin içinden de şarjı kapat: CELL değişirken şarj açık kalmasın.
  if (!wr8(0x0F, kReg0F)) { comm = true; bad = 0x0F; return false; }
  for (auto& x : r)
    if (x.w16 ? !wr16(x.a, x.v) : !wr8(x.a, uint8_t(x.v))) { comm = true; bad = x.a; return false; }
  return matches(r, bad, comm);
}

bool Bq25798::charging(const std::vector<RegVal>& r, uint8_t& bad, bool& comm) {
  uint8_t v;
  comm = !rd8(0x0F, v);
  // Gözetim sayacı dolarsa entegre EN_CHG bitini kendisi siler, diğer yazmaçlar aynı kalabilir.
  if (comm || (v & 0x24) != kEnChg) { bad = 0x0F; return false; }
  return matches(r, bad, comm);
}

bool Bq25798::probe() {
  uint8_t v;
  return rd8(0x48, v) && (v >> 3 & 7) == 3;
}

bool Bq25798::enableCharge(bool on) {
  uint8_t want = on ? kReg0F | kEnChg : kReg0F, v;
  // EN_HIZ bitine gereksiz yazmamak için önce oku: 0 yazmak zayıf kaynak denemesini yeniden başlatır.
  if (!rd8(0x0F, v)) return false;
  if (v == want) return true;
  if (!on && !(v & kEnChg)) return true;
  if (!wr8(0x0F, want)) return false;
  return rd8(0x0F, v) && (v & kEnChg) == (want & kEnChg);
}

bool Bq25798::kick(const Config& c) { return wr8(0x10, uint8_t(2 << 6 | c.in.ovp << 4 | 1 << 3 | c.chg.wd)); }

bool Bq25798::readStatus(BqStatus& s) {
  uint8_t b[7];  // 1B..21
  s.ok = bus_.read(0x1B, b, 7);
  if (!s.ok) return false;
  s.dpm = b[0] & 0xC0;
  s.wdExpired = b[0] & 0x20;
  s.pg = b[0] & 0x08;
  s.ac2 = b[0] & 0x04;
  s.ac1 = b[0] & 0x02;
  s.vbus = b[0] & 0x01;
  s.chg = b[1] >> 5;
  s.treg = b[2] & 0x04;
  s.timerExpired = b[3] & 0x0E;
  s.tsCold = b[4] & 0x08;
  s.tsCool = b[4] & 0x04;
  s.tsWarm = b[4] & 0x02;
  s.tsHot = b[4] & 0x01;
  s.vbatOvp = b[5] & 0x20;
  s.tshut = b[6] & 0x04;
  uint8_t m;
  if (!rd8(0x13, m)) { s.ok = false; return false; }
  src_ = !s.vbus ? 0 : (m & 0x40) ? 1 : (m & 0x80) ? 2 : 0;
  return true;
}

bool Bq25798::startAdc() {
  adcRun_ = wr8(0x2E, kAdcOneShot);
  return adcRun_;
}

bool Bq25798::pollAdc(BqAdc& a) {
  uint8_t c;
  if (!rd8(0x2E, c)) return false;
  if (!adcRun_) { startAdc(); return false; }
  if (c & 0x80) return false;  // Çevrim sürüyor
  // ADC_RATE silinmişse entegre sıfırlanmış, çevrim bitmemiştir. Yazmaçta eski ölçüm durur.
  if (!(c & 0x40)) { startAdc(); return false; }
  uint8_t b[18];               // 31..42
  bool ok = bus_.read(0x31, b, 18);
  startAdc();
  if (!ok) return false;
  auto w = [&](int k) { return int16_t(b[k] << 8 | b[k + 1]); };
  auto u = [&](int k) { return uint16_t(b[k] << 8 | b[k + 1]); };
  // Entegre ölçüm ortasında sıfırlandıysa bütün sonuçlar sıfır okunur.
  if (u(4) == 0 && u(10) == 0 && u(12) == 0 && u(14) == 0) return false;
  a.ibus = w(0) / 1000.0f;
  a.ibat = w(2) / 1000.0f;
  a.vbus = u(4) / 1000.0f;
  a.v1 = u(6) / 1000.0f;
  a.v2 = u(8) / 1000.0f;
  a.vbat = u(10) / 1000.0f;
  a.vsys = u(12) / 1000.0f;
  a.ts = u(14) * 0.000976563f;
  a.td = w(16) * 0.5f;
  a.tb = ntcTemp(a.ts);
  return true;
}

bool Bq25798::selectSource(const std::string& want, const BqStatus& s, bool clearFault) {
  uint8_t r12, r13, r0f;
  if (!rd8(0x12, r12) || !rd8(0x13, r13)) return false;
  const bool dis = r12 & 0x80;
  if (clearFault && rd8(0x0F, r0f) && (r0f & 0x04)) wr8(0x0F, uint8_t(r0f & ~0x04));  // EN_HIZ
  if (want == "auto") return dis && clearFault ? wr8(0x12, r12 & 0x7F) : true;
  const bool one = want == "j1";
  const bool wanted = one ? s.ac1 : s.ac2, other = one ? s.ac2 : s.ac1;
  const uint8_t en = one ? 0x40 : 0x80;
  if (wanted) {
    if (dis && !wr8(0x12, r12 & 0x7F)) return false;
    if ((r13 & 0xC0) != en) return wr8(0x13, uint8_t((r13 & 0x3F) | en));
    return true;
  }
  // Yalnız izin verilmeyen giriş dolu: ikisini de kapat.
  if (other && !dis) return wr8(0x12, r12 | 0x80);
  return true;
}

float Bq25798::ntcTemp(float x) {
  if (!(x > 0.10f && x < 0.82f)) return NAN;  // Kısa devre veya kopuk (kopukta %85,2)
  float rp = kR10 * x / (1 - x), inv = 1 / rp - 1 / kR9;
  if (inv <= 0) return NAN;
  float r = 1 / inv;
  if (r >= kNtc[0][1]) return NAN;
  for (int i = 1; i < kNtcN; i++)
    if (r >= kNtc[i][1]) {
      float a = std::log(kNtc[i - 1][1]), b = std::log(kNtc[i][1]);
      return kNtc[i - 1][0] + (kNtc[i][0] - kNtc[i - 1][0]) * (a - std::log(r)) / (a - b);
    }
  return kNtc[kNtcN - 1][0];
}

float Bq25798::ntcRatio(float t) {
  float r = kNtc[0][1];
  for (int i = 1; i < kNtcN; i++)
    if (t <= kNtc[i][0] || i == kNtcN - 1) {
      float f = (t - kNtc[i - 1][0]) / (kNtc[i][0] - kNtc[i - 1][0]);
      r = std::exp(std::log(kNtc[i - 1][1]) + f * (std::log(kNtc[i][1]) - std::log(kNtc[i - 1][1])));
      break;
    }
  float rp = 1 / (1 / r + 1 / kR9);
  return rp / (rp + kR10);
}

}  // namespace btc
