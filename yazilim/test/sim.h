// Bilgisayar testi için kart benzetimi: BQ25798 yazmaç davranışı, batarya, yük ve NTC.
#pragma once
#include <cstring>
#include <random>

#include "../lib/btc/app.h"

namespace sim {
using namespace btc;

struct Plant {
  // Dış dünya
  float vin1 = 15, vin2 = 0;
  bool bat = true, ntc = true;
  int cells = 3;
  float capAh = 2.2f, soc = 0.4f, rint = 0.12f, tb = 24, td = 32;
  float rload = 8.2f, shuntGain = 1, shuntOfs = 0;
  bool loadOn = true, q8Stuck = false, i2cDead = false;
  float i2cErr = 0;  // Tek tek işlemlerin bozulma olasılığı
  // Kart çıkışları
  bool chgPin = false, fan = false;
  float duty = 0;
  // Sonuç
  double t = 0, ahOut = 0, ahIn = 0;
  float vbat = 0, iload = 0, ichg = 0;
  int violations = 0;
  std::string why;
  std::mt19937 rng{7};

  bool glitch() { return i2cErr > 0 && std::uniform_real_distribution<float>(0, 1)(rng) < i2cErr; }
  float noise(float a) { return std::uniform_real_distribution<float>(-a, a)(rng); }
  static float ocv(float s) {
    static const float T[][2] = {{0, 2.6f}, {.03f, 3.2f}, {.1f, 3.5f}, {.2f, 3.6f}, {.4f, 3.71f}, {.6f, 3.87f}, {.8f, 4.04f}, {.9f, 4.11f}, {1, 4.2f}, {1.2f, 4.45f}};
    for (int i = 1; i < 10; i++)
      if (s <= T[i][0]) return T[i - 1][1] + (T[i][1] - T[i - 1][1]) * (s - T[i - 1][0]) / (T[i][0] - T[i - 1][0]);
    return 4.45f;
  }
  void bad(const char* w) { if (!violations++) why = w; }
};

class Bq : public I2cBus {
 public:
  explicit Bq(Plant& p) : p_(p) { por(); }
  uint8_t r[0x49];
  float wd = 0, adcT = -1;
  double chgT = 0;
  int stat = 0;
  bool pg = false, powered = false, timerExp = false, wdExp = true;
  float pgT = 0;
  uint32_t writes = 0;

  uint16_t r16(int a) const { return uint16_t(r[a] << 8 | r[a + 1]); }
  void w16(int a, uint16_t v) { r[a] = uint8_t(v >> 8); r[a + 1] = uint8_t(v); }
  void cellDefaults() {
    static const uint16_t vr[4] = {420, 840, 1260, 1680};
    int c = r[0x0A] >> 6;
    r[0x00] = uint8_t((sysMin(c + 1) * 1000 - 2500) / 250);
    w16(0x01, vr[c]);
    w16(0x03, 100);
  }
  static float sysMin(int n) { return hw::sysMin(n); }
  void por() {
    memset(r, 0, sizeof r);
    r[0x05] = 0x24; w16(0x06, 300); r[0x08] = 0xC3; r[0x09] = 5; r[0x0A] = 0x23; w16(0x0B, 0xDC); r[0x0D] = 0x4B; r[0x0E] = 0x3D; r[0x0F] = 0xA2;
    r[0x10] = 0x85; r[0x11] = 0x40; r[0x13] = 0x01; r[0x14] = 0x16; r[0x15] = 0xAA; r[0x16] = 0xC0; r[0x17] = 0x7A; r[0x18] = 0x54; r[0x2E] = 0x30; r[0x48] = 0x19;
    cellDefaults();
    stat = 0; adcT = -1; wdExp = true; wd = 0; timerExp = false; chgT = 0;
  }

  bool read(uint8_t a, uint8_t* b, size_t n) override {
    if (p_.i2cDead || !powered || p_.glitch()) return false;
    status();
    for (size_t i = 0; i < n; i++) b[i] = a + i < 0x49 ? r[a + i] : 0xFF;
    return true;
  }
  bool write(uint8_t a, const uint8_t* b, size_t n) override {
    if (p_.i2cDead || !powered || p_.glitch()) return false;
    writes++;
    if (wdExp) { wdExp = false; wd = 0; }
    if (n == 2) {
      uint16_t v = uint16_t(b[0] << 8 | b[1]);
      if (a == 0x01) {
        static const int lo[4] = {300, 500, 1000, 1400}, hi[4] = {499, 999, 1399, 1880};
        int c = r[0x0A] >> 6;
        if (v >= lo[c] && v <= hi[c]) w16(a, v);  // Aralık dışı yazım sessizce yok sayılır
      } else if (a == 0x03) { if (v >= 5 && v <= 500) w16(a, v); }
      else if (a == 0x06) { if (v >= 10 && v <= 330) w16(a, std::min<uint16_t>(v, 300)); }
      return true;
    }
    uint8_t v = b[0];
    if (a == 0x0A) {
      bool ch = (v >> 6) != (r[a] >> 6);
      r[a] = v;
      if (ch) cellDefaults();
    } else if (a == 0x10) {
      if (v & 8) wd = 0;
      r[a] = v & ~8;
    } else if (a == 0x0F) {
      if (!(r[a] & 0x20) && (v & 0x20)) { stat = 0; chgT = 0; }
      r[a] = v;
    } else if (a == 0x2E) {
      r[a] = v;
      if (v & 0x80) adcT = 0.216f;
    } else if (a < 0x19 || a == 0x2F || a == 0x30) r[a] = v;
    return true;
  }

  void status() {
    bool in1 = p_.vin1 > 3.6f, in2 = p_.vin2 > 3.6f;
    float vbus = vbusNow();
    r[0x1B] = uint8_t((dpm ? 0x80 : 0) | (wdExp ? 0x20 : 0) | (pg ? 8 : 0) | (in2 ? 4 : 0) | (in1 ? 2 : 0) | (vbus > 3.4f ? 1 : 0));
    r[0x1C] = uint8_t(stat << 5);
    r[0x1E] = timerExp ? 8 : 0;
    bool open = !p_.ntc;
    r[0x1F] = uint8_t((open || p_.tb < 0 ? 8 : 0) | (!open && p_.tb >= 0 && p_.tb < 10 ? 4 : 0) | (!open && p_.tb > 45 && p_.tb <= 60 ? 2 : 0) | (!open && p_.tb > 60 ? 1 : 0));
    r[0x20] = p_.vbat > r16(1) * 0.0104f ? 0x20 : 0;
    r[0x21] = 0;
  }
  float vbusNow() const {
    if (r[0x12] & 0x80) return 0;
    if (r[0x13] & 0x40) return p_.vin1;
    if (r[0x13] & 0x80) return p_.vin2;
    return 0;
  }
  bool dpm = false;

  // Şarj akımını hesaplar
  float step(float dt) {
    bool pw = p_.vin1 > 3.4f || p_.vin2 > 3.4f || p_.vbat > 2.8f;
    if (pw != powered) { powered = pw; if (pw) por(); else { stat = 0; pg = false; pgT = 0; } }
    if (!powered) return 0;
    // Giriş anahtarı: etkin yol ölürse diğerine geçer
    bool in1 = p_.vin1 > 3.6f, in2 = p_.vin2 > 3.6f;
    if (!(r[0x12] & 0x80)) {
      if ((r[0x13] & 0x40) && !in1) r[0x13] &= ~0x40;
      if ((r[0x13] & 0x80) && !in2) r[0x13] &= ~0x80;
      if (!(r[0x13] & 0xC0)) { if (in1) r[0x13] |= 0x40; else if (in2) r[0x13] |= 0x80; }
    }
    if (!in1 && !in2) r[0x12] &= 0x7F;
    bool vb = vbusNow() > 3.6f;
    if (vb) {
      pgT += dt;
      if (!pg && pgT > 0.25f) { pg = true; w16(0x06, 300); r[0x05] = uint8_t((vbusNow() - (vbusNow() >= 7 ? 1.4f : .7f)) * 10); r[0x0F] &= ~4; }
    } else { pg = false; pgT = 0; }
    static const float W[8] = {0, .5f, 1, 2, 20, 40, 80, 160};
    float lim = W[r[0x10] & 7];
    if (lim > 0 && !wdExp) {
      wd += dt;
      if (wd > lim) {
        wdExp = true;
        bool stop = r[0x09] & 0x20;
        w16(0x03, 100); r[0x0E] = 0x3D; r[0x0F] = stop ? 0x82 : 0xA2; r[0x10] = 0x85; r[0x2E] = 0x30; adcT = -1;
      }
    }
    if (adcT >= 0 && (r[0x2E] & 0x80)) {
      bool ok = vbusNow() > 3.4f || p_.vbat > 3.2f;  // TS kanalı açıkken yalnız batarya: 3,2 V
      if (ok) adcT -= dt;
      if (adcT < 0) {
        adcT = -1;
        r[0x2E] &= 0x7F;
        auto put = [&](int a, float v) { w16(a, uint16_t(int16_t(std::lround(v)))); };
        put(0x31, p_.ichg * p_.vbat / std::max(vbusNow(), 1.0f) * 1060 + 60 * (pg ? 1 : 0));
        put(0x33, p_.ichg * 1000 + p_.noise(3) * (p_.ichg > 0));
        put(0x35, vbusNow() * 1000);
        put(0x37, p_.vin1 * 1000);
        put(0x39, p_.vin2 * 1000);
        put(0x3B, p_.vbat * 1000 + p_.noise(2));
        put(0x3D, std::max(p_.vbat, pg ? sysMin((r[0x0A] >> 6) + 1) : 0) * 1000);
        put(0x3F, (p_.ntc ? Bq25798::ntcRatio(p_.tb) : 0.852f) / 0.000976563f);
        put(0x41, p_.td * 2);
      }
    }
    // Şarj
    dpm = false;
    const float vreg = r16(1) * 0.01f, ich = r16(3) * 0.01f, iterm = (r[0x09] & 31) * 0.04f, ipre = (r[0x08] & 63) * 0.04f;
    const bool en = p_.chgPin && (r[0x0F] & 0x20) && !(r[0x0F] & 4) && pg;
    if (en && (r[0x18] & 1)) p_.bad("TS_IGNORE açık");
    if (!en) { stat = 0; return 0; }
    if (!p_.ntc || p_.tb < 0 || p_.tb > 60) { stat = 0; return 0; }
    if (stat == 7 || timerExp) { if (timerExp) stat = 0; return 0; }
    if (!p_.bat) { stat = 4; termT += dt; if (termT > 1) { stat = 7; termT = 0; } return 0; }
    const float o = p_.cells * Plant::ocv(p_.soc);
    float i = p_.vbat < vreg * .714f ? ipre : ich;
    stat = p_.vbat < vreg * .714f ? 2 : 3;
    if (p_.tb < 10) i *= .2f;
    if (p_.tb > 45) i *= .4f;
    const float il = r16(6) * 0.01f * vbusNow() * 0.92f / std::max(p_.vbat, 1.0f);
    if (i > il) { i = il; dpm = true; }
    if (o + i * p_.rint >= vreg) { i = std::max(0.0f, (vreg - o) / p_.rint); stat = 4; dpm = false; }
    if (stat == 4 && i < iterm) { stat = 7; i = 0; }
    static const float H[4] = {5, 8, 12, 24};
    chgT += dt;
    if (chgT > H[r[0x0E] >> 1 & 3] * 3600) timerExp = true;
    return i;
  }

 private:
  Plant& p_;
  float termT = 0;
};

class SimBoard : public Board {
 public:
  Plant p;
  Bq bq{p};
  uint64_t t = 1000, epoch0 = 1790000000000ull;
  I2cBus& i2c() override { return bq; }
  void chgPin(bool on) override { p.chgPin = on; }
  void pwm(float d) override { p.duty = d; }
  void pwmFreq(float) override {}
  void fan(bool on) override { p.fan = on; }
  float shuntA() override { return p.iload * p.shuntGain + p.shuntOfs + p.noise(0.004f); }
  uint64_t ms() override { return t; }
  uint64_t epochMs() override { return epoch0 + t; }

  void step(float dt) {
    t += uint64_t(std::lround(dt * 1000));
    p.t += dt;
    const float d = p.q8Stuck ? 1 : p.duty, o = p.bat ? p.cells * Plant::ocv(p.soc) : 0;
    p.ichg = bq.step(dt);
    const float R = p.rload + 0.1f + 0.05f;
    if (p.bat) {
      p.iload = p.loadOn && d > 0 ? d * o / (R + d * p.rint) : 0;
      p.vbat = o + (p.ichg - p.iload) * p.rint;
    } else {
      p.iload = 0;
      p.vbat = d > 0 ? 0 : bq.pg ? (p.ichg > 0 || bq.stat ? bq.r16(1) * 0.01f : 2.5f) : 0;
    }
    if (p.bat) p.soc += (p.ichg - p.iload) * dt / 3600 / p.capAh;
    p.ahOut += p.iload * dt / 3600;
    p.ahIn += p.ichg * dt / 3600;
    // Değişmezler
    if (p.chgPin && p.duty > 0) p.bad("şarj ve deşarj birlikte açık");
    if (p.chgPin && (bq.r[0x0F] & 0x20) && bq.powered) {
      if ((bq.r[0x0A] >> 6) + 1 != p.cells && p.bat && !allowWrongCells) p.bad("yanlış hücre sayısıyla şarj");
      if (bq.r16(1) * 0.01f > 4.2f * ((bq.r[0x0A] >> 6) + 1) + 0.001f) p.bad("VREG 4,2 V/hücre üstünde");
      if (bq.r16(3) > 300) p.bad("ICHG 3 A üstünde");
    }
    if (p.bat && p.vbat > 4.3f * p.cells) p.bad("batarya aşırı doldu");
  }
  bool allowWrongCells = false;
};

struct SimSys : Sys {
  SimBoard& b;
  bool set = true, restarted = false;
  int net = 0;
  uint64_t freeB = 9000000;
  explicit SimSys(SimBoard& x) : b(x) {}
  void restart() override { restarted = true; }
  void netChanged() override { net++; }
  uint64_t epochMs() override { return b.epochMs(); }
  bool epochSet() override { return set; }
  void setEpoch(uint64_t ms) override { b.epoch0 = ms - b.t; set = true; }
  void devInfo(JOut& o) override { o.key("ip").str("127.0.0.1").key("rssi").num(-50, 0).key("up").num(b.t / 1000, 0); }
  uint64_t freeBytes() override { return freeB; }
};

}  // namespace sim
