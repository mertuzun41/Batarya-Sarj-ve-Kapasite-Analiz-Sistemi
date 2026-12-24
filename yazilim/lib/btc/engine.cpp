#include "engine.h"

#include <algorithm>

namespace btc {

const char* const kCsvHead = "n,t,st,loop,step,vb,ib,vin,iin,vs,tb,td,d,mah,wh\n";

const char* stKey(St s) {
  static const char* const k[] = {"idle", "charge", "discharge", "rest", "paused", "done", "fault"};
  return k[int(s)];
}
const char* fltKey(Flt f) {
  static const char* const k[] = {"", "ntc_open", "over_temp", "too_cold", "die_temp", "vbat_low", "vbat_high", "vin_lost", "over_cur", "load_open", "load_stuck", "watchdog", "max_time", "link_lost", "reg_mismatch", "no_charge"};
  return k[int(f)];
}
const char* fltText(Flt f) {
  static const char* const k[] = {"", "NTC okunmuyor", "Batarya çok ısındı", "Batarya çok soğuk", "BQ25798 çok ısındı", "Batarya gerilimi alt sınırın altında", "Batarya gerilimi üst sınırın üstünde", "Güç girişi kesildi",
                                  "Akım sınırı aşıldı", "Yükten akım geçmiyor", "Yük kapanmıyor", "BQ25798 haberleşme zaman aşımı", "Süre sınırı doldu", "Tarayıcı bağlantısı koptu", "BQ25798 ayarı kabul etmedi", "Şarj başlamadı"};
  return k[int(f)];
}

std::string trNum(float v, int dec) {
  char b[24];
  snprintf(b, sizeof b, "%.*f", dec, v);
  for (char* p = b; *p; p++)
    if (*p == '.') *p = ',';
  return b;
}

std::string teleJson(const Tele& t) {
  JOut o;
  o.s.reserve(320);
  o.obj().key("n").num(t.n, 0).key("t").num(double(t.t), 0).key("run").num(t.run, 0).key("st").str(stKey(t.st)).key("chg").num(t.chg, 0).key("loop").num(t.loop, 0).key("step").num(t.step, 0);
  o.key("el").num(t.el, 0).key("tot").num(t.tot, 0).key("vb").num(t.vb, 3).key("ib").num(t.ib, 3).key("vin").num(t.vin, 2).key("iin").num(t.iin, 3).key("src").num(t.src, 0).key("v1").num(t.v1, 2).key("v2").num(t.v2, 2);
  o.key("vs").num(t.vs, 2).key("tb").num(t.tb, 1).key("td").num(t.td, 1).key("d").num(t.d, 3).key("fan").num(t.fan, 0).key("mah").num(t.mah, 1).key("wh").num(t.wh, 3).key("flt").str(fltKey(t.flt)).endObj();
  return o.s;
}

std::string teleCsv(const Tele& t) {
  char b[64];
  std::string s;
  s.reserve(120);
  auto f = [&](float v, int d) {
    s += ',';
    if (std::isfinite(v)) { snprintf(b, sizeof b, "%.*f", d, v); s += b; }
  };
  snprintf(b, sizeof b, "%lu,%llu,%s,%d,%d", (unsigned long)t.n, (unsigned long long)t.t, stKey(t.st), t.loop, t.step);
  s = b;
  f(t.vb, 3); f(t.ib, 3); f(t.vin, 2); f(t.iin, 3); f(t.vs, 2); f(t.tb, 1); f(t.td, 1); f(t.d, 3); f(t.mah, 1); f(t.wh, 3);
  s += '\n';
  return s;
}

Engine::Engine(Board& b, Sink& s) : b_(b), s_(s), bq_(b.i2c()) {}

void Engine::begin(const Settings& s) {
  allOff();
  set_ = s;
  now_ = lastTick_ = tSec_ = b_.ms();
  b_.pwmFreq(set_.cfg.dis.pwm);
}

void Engine::setSettings(const Settings& s) {
  set_ = s;
  dirty_ = true;
  if (!active()) b_.pwmFreq(set_.cfg.dis.pwm);
}

// Çıkışların kapandığı tek yer. Önce bacaklar: I2C yanıt vermese de ikisi de kapanır.
void Engine::allOff() {
  b_.pwm(0);
  b_.chgPin(false);
  if (out_ != Out::Off)
    for (auto& h : hist_) h.clear();
  out_ = Out::Off;
  duty_ = integ_ = 0;
  chgOffPending_ = !bq_.enableCharge(false);
  tOffTry_ = now_;
}

bool Engine::wifiWanted() const {
  if (!active()) return true;
  return run_.prog.wifi == WifiMode::On || (run_.prog.wifi == WifiMode::Alt && run_.loop % 2 == 0);
}

// ───────── Komutlar ─────────

std::string Engine::start(const Program& in) {
  now_ = b_.ms();
  if (active()) return "Başka bir test çalışıyor";
  if (busy_) return "Yazılım yükleniyor";
  const Config& c = set_.cfg;
  const Profile& p = set_.prof();
  const int n = p.cells;
  if (!fresh()) return "BQ25798 okunamıyor. Bataryayı veya güç girişini bağla";
  if (!(vb_ > hw::kNoBat)) return "Batarya görünmüyor";
  const float vc = vb_ / n;
  if (vc < hw::kVcellMin || vc > 4.25f) return trNum(vb_, 2) + " V, " + std::to_string(n) + "S pakete uymuyor";
  const float tb = c.cal[CalTb].apply(adc_.tb);
  if (!std::isfinite(tb)) return "NTC okunmuyor";
  if (tb < c.prot.tmin || tb >= p.tmax) return "Batarya sıcaklığı sınırların dışında";
  if (adc_.td >= c.prot.tdie) return "BQ25798 çok sıcak";
  if (!p.bms) return "Paketin BMS'i onaylanmadı";
  if (rawAvg_ > 0.25f) return "Yük kapalıyken akım okunuyor. J8 ve Q8'i kontrol et";

  Program g = in;
  bool needVin = false;
  std::vector<std::string> notes;
  for (auto& s : g.steps) {
    if (s.k == Kind::Charge) {
      needVin = true;
      if (s.v > p.vcell + 1e-4f) { s.v = p.vcell; notes.push_back("Hedef gerilim paket sınırına indirildi: " + trNum(p.vcell, 2) + " V/hücre"); }
      if (s.i > p.ichg + 1e-4f) { s.i = p.ichg; notes.push_back("Şarj akımı paket sınırına indirildi: " + trNum(p.ichg, 2) + " A"); }
    } else if (s.k == Kind::Discharge) {
      if (s.vc < p.vcut - 1e-4f) { s.vc = p.vcut; notes.push_back("Kesme gerilimi paket sınırına çıkarıldı: " + trNum(p.vcut, 2) + " V/hücre"); }
      const float full = loadMax(c, p.vcell * n), im = s.res ? full : s.i;
      if (im > c.dis.imax + 1e-3f) return trNum(im, 2) + " A, yük akımı sınırını (" + trNum(c.dis.imax, 2) + " A) aşıyor";
      const float pw = s.res ? im * im * c.dis.r : std::min(im, full) * full * c.dis.r;
      if (pw > c.dis.pmax) return "Yükte " + trNum(pw, 0) + " W oluşur, sınır " + trNum(c.dis.pmax, 0) + " W";
    }
  }
  if (needVin && !stat_.pg) return "Güç girişi yok. J1 veya J2'ye kaynak bağla";
  std::string why;
  if (!s_.canRecord(why)) return why;

  allOff();
  run_ = RunInfo();
  run_.prog = g;
  run_.prof = p;
  run_.cfg = c;
  flt_ = Flt::None;
  linkLost_ = 0;
  b_.pwmFreq(c.dis.pwm);
  log(LogK::Info, g.name + " başlatıldı, " + std::to_string(n) + "S");
  for (auto& m : notes) log(LogK::Warn, m);
  newLoopMeta();
  enter();
  // Sonuç yalnız yük kolunu ölçer; kaynak yokken kartın tüketimi de bataryadan gider.
  bool hasDis = false;
  for (auto& s : g.steps) hasDis |= s.k == Kind::Discharge;
  if (hasDis && !stat_.pg) log(LogK::Warn, "Güç girişi yok, kart da bataryadan besleniyor. Ölçülen kapasite kartın tüketimini içermez");
  publish();
  s_.changed();
  return "";
}

void Engine::newLoopMeta() {
  run_.id = s_.nextRunId();
  run_.t0 = b_.epochMs();
  tot_ = 0;
  perN_ = 0;
  meta_ = RunMeta();
  meta_.id = run_.id;
  meta_.t0 = run_.t0;
  meta_.name = run_.prog.name;
  meta_.prof = run_.prof.name;
  meta_.cells = run_.prof.cells;
  meta_.cap = run_.prof.cap;
  meta_.wifi = run_.prog.wifi == WifiMode::On || (run_.prog.wifi == WifiMode::Alt && run_.loop % 2 == 0);
  s_.runStart(meta_);
}

void Engine::saveDischarge() {
  meta_.mah = float(mah_);
  meta_.wh = float(wh_);
  meta_.i = onT_ > 0 ? float(mah_ / 1000 / (onT_ / 3600)) : 0;
}

void Engine::finishRun(const char* end) {
  if (st_ == St::Discharge || (st_ == St::Paused && was_ == St::Discharge)) saveDischarge();
  meta_.end = end;
  meta_.dur = float(tot_);
  s_.runEnd(meta_);
}

void Engine::stop(const char* why) {
  now_ = b_.ms();
  allOff();
  if (!active()) return;
  finishRun("stop");
  st_ = St::Idle;
  dirty_ = true;
  fanUntil_ = now_ + uint64_t(run_.cfg.fan.after * 1000);
  run_.id = 0;
  log(LogK::Warn, why);
  publish();
  s_.changed();
}

std::string Engine::pause() {
  if (!active() || st_ == St::Paused) return "Duraklatılacak test yok";
  now_ = b_.ms();
  allOff();
  was_ = st_;
  st_ = St::Paused;
  log(LogK::Info, "Duraklatıldı");
  publish();
  return "";
}

std::string Engine::resume() {
  if (st_ != St::Paused) return "Duraklatılmış test yok";
  now_ = b_.ms();
  if (!fresh()) return "BQ25798 okunamıyor";
  st_ = was_;
  setPhase(0);
  integ_ = 0;
  applyTry_ = 0;
  log(LogK::Info, "Devam ediyor");
  publish();
  return "";
}

std::string Engine::skip() {
  if (!active()) return "Çalışan test yok";
  now_ = b_.ms();
  allOff();
  log(LogK::Warn, "Adım elle atlandı");
  if (st_ == St::Paused) st_ = was_;
  nextStep();
  publish();
  return "";
}

void Engine::ack() {
  if (active()) return;
  st_ = St::Idle;
  flt_ = Flt::None;
  run_.id = 0;
  dirty_ = true;
  publish();
  s_.changed();
}

// ───────── Adım akışı ─────────

void Engine::enter() {
  const Step& s = step();
  st_ = s.k == Kind::Charge ? St::Charge : s.k == Kind::Rest ? St::Rest : St::Discharge;
  el_ = mah_ = wh_ = onT_ = 0;
  integ_ = duty_ = 0;
  cutN_ = 0;
  applyTry_ = driftN_ = 0;
  jeitaLogged_ = srcSet_ = false;
  hNtc_ = hHot_ = hCold_ = hDie_ = hOvp_ = hWd_ = hVin_ = hCur_ = hPow_ = hOpen_ = hNoChg_ = Hold();
  setPhase(0);
  log(LogK::Info, s.k == Kind::Charge ? "Şarj başladı" : s.k == Kind::Rest ? "Dinlenme başladı" : "Deşarj başladı");
}

void Engine::nextStep() {
  allOff();
  if (st_ == St::Discharge) {
    saveDischarge();
    log(LogK::Info, "Deşarj bitti: " + trNum(meta_.mah, 0) + " mAh, " + trNum(meta_.wh, 2) + " Wh");
  } else if (st_ == St::Charge) {
    log(LogK::Info, "Şarj bitti: " + trNum(float(mah_), 0) + " mAh");
  }
  if (run_.step + 1 < int(run_.prog.steps.size())) {
    run_.step++;
    enter();
    return;
  }
  st_ = St::Rest;  // Deşarj sonucu yukarıda yazıldı, finishRun yeniden hesaplamasın
  finishRun("ok");
  if (run_.loop + 1 < run_.prog.loops) {
    run_.loop++;
    run_.step = 0;
    newLoopMeta();
    log(LogK::Info, "Tur " + std::to_string(run_.loop + 1) + "/" + std::to_string(run_.prog.loops));
    enter();
    s_.changed();
    return;
  }
  st_ = St::Done;
  dirty_ = true;
  fanUntil_ = now_ + uint64_t(run_.cfg.fan.after * 1000);
  log(LogK::Info, "Program tamamlandı");
  publish();
  s_.changed();
}

void Engine::trip(Flt f, const std::string& extra) {
  allOff();
  if (active()) finishRun("fault");
  else if (st_ == St::Idle) run_ = RunInfo();
  st_ = St::Fault;
  flt_ = f;
  dirty_ = true;
  fanUntil_ = now_ + uint64_t(run_.cfg.fan.after * 1000);
  log(LogK::Err, std::string(fltText(f)) + (extra.empty() ? "" : ": " + extra));
  publish();
  s_.changed();
}

// ───────── 10 ms döngüsü ─────────

void Engine::tick() {
  now_ = b_.ms();
  float dt = (now_ - lastTick_) / 1000.0f;
  if (dt <= 0) return;
  lastTick_ = now_;
  // Döngü takıldıysa o sırada akım denetimi yoktu, ölçülen kapasite de eksiktir.
  if (dt > 2) {
    dt = 2;
    if (out_ != Out::Off) trip(Flt::Watchdog, "denetim döngüsü durdu");
  }

  // Yük akımı her döngüde ölçülür, çıkış kapalıyken de: Q8 kısa devresi böyle görülür.
  const float raw = b_.shuntA();
  const bool rawOk = std::isfinite(raw);
  if (rawOk) {
    rawAvg_ += (raw - rawAvg_) * std::min(1.0f, dt / 0.25f);
    il_ = std::max(0.0f, cfg().cal[CalIl].apply(raw));
    il100_ += raw;
    if (++il100N_ >= 10) {
      if (out_ != Out::Dis || phSec() > cfg().dis.ramp + 2) hist_[CalIl].add(il100_ / il100N_);
      il100_ = 0;
      il100N_ = 0;
    }
  }

  // Entegre okumaları
  if (now_ - tPollA_ >= 50) {
    tPollA_ = now_;
    if (bq_.pollAdc(adc_)) { tAdc_ = now_; adcOk_ = true; onAdc(); }
  }
  if (now_ - tPollS_ >= 200) {
    tPollS_ = now_;
    if (bq_.readStatus(stat_)) tStat_ = now_;
  }
  if (out_ != Out::Chg && chgOffPending_ && now_ - tOffTry_ >= 100) {
    tOffTry_ = now_;
    chgOffPending_ = !bq_.enableCharge(false);
  }

  if (active()) tot_ += dt;
  if (st_ == St::Charge || st_ == St::Discharge || st_ == St::Rest) {
    el_ += dt;
    if (!rawOk && st_ == St::Discharge) trip(Flt::OverCur, "akım ölçülemiyor");
    else protections(dt);
  }
  if (st_ == St::Charge) doCharge(dt);
  else if (st_ == St::Discharge) doDischarge(dt);
  else if (st_ == St::Rest && el_ >= step().m * 60) nextStep();

  // Yük kapalıyken akım varsa Q8 kapanmıyor demektir. Yazılım bunu kesemez, kullanıcıyı uyarır.
  if (hStuck_.over(out_ != Out::Dis && rawAvg_ > 0.25f, dt, 1.5f) && flt_ != Flt::LoadStuck) trip(Flt::LoadStuck, "paketi J3'ten ayır");

  const float ib = out_ == Out::Dis ? -il_ : out_ == Out::Chg && std::isfinite(adc_.ibat) ? std::max(0.0f, cfg().cal[CalIc].apply(adc_.ibat)) : 0;
  if (out_ != Out::Off && std::isfinite(vb_)) {
    const float a = std::fabs(ib);
    secI_ += double(ib) * dt;
    secT_ += dt;
    onT_ += dt;
    mah_ += a * dt / 3.6;
    wh_ += double(a) * vb_ * dt / 3600;
  }

  if (now_ - tSec_ >= 1000) second();
}

void Engine::onAdc() {
  vb_ = cfg().cal[CalVb].apply(adc_.vbat);
  secV_ += vb_;
  secVN_++;
  hist_[CalVb].add(adc_.vbat);
  hist_[CalIc].add(adc_.ibat);
  if (std::isfinite(adc_.tb)) hist_[CalTb].add(adc_.tb); else hist_[CalTb].clear();
  if (!hasRun()) return;
  const int n = run_.prof.cells;
  const float low = st_ == St::Discharge ? 2.3f * n : n == 1 ? 2.6f : 2.4f * n;
  lowN_ = vb_ < low ? lowN_ + 1 : 0;
  highN_ = vb_ > 4.27f * n ? highN_ + 1 : 0;
  cutN_ = st_ == St::Discharge && out_ == Out::Dis && vb_ <= cutoff() ? cutN_ + 1 : 0;
}

// Girişsiz 1S pakette BQ25798'in ölçümü 3,2 V altında durur (7.3.10). Kesme bunun üstünde kalmalı.
float Engine::cutoff() const {
  const float v = step().vc * run_.prof.cells;
  return run_.prof.cells == 1 && !stat_.vbus ? std::max(v, 3.3f) : v;
}

void Engine::protections(float dt) {
  const Config& c = run_.cfg;
  const Profile& p = run_.prof;
  if (!fresh()) {
    // Bir çevrim yaklaşık 0,25 s sürer. 3 s boyunca taze ölçüm yoksa durum bilinmiyor demektir.
    if (now_ - std::max(tAdc_, phAt_) > 3000 || now_ - std::max(tStat_, phAt_) > 2000) return trip(Flt::Watchdog);
    return;
  }
  const float tb = c.cal[CalTb].apply(adc_.tb);
  if (hNtc_.over(!std::isfinite(tb), dt, 1)) return trip(Flt::NtcOpen);
  if (hHot_.over(tb >= p.tmax, dt, 2)) return trip(Flt::OverTemp, trNum(tb, 1) + " °C");
  if (hCold_.over(tb < c.prot.tmin, dt, 2)) return trip(Flt::TooCold, trNum(tb, 1) + " °C");
  if (hDie_.over(adc_.td >= c.prot.tdie || stat_.tshut, dt, 2)) return trip(Flt::DieTemp, trNum(adc_.td, 0) + " °C");
  if (highN_ >= 3) return trip(Flt::VbatHigh, trNum(vb_, 2) + " V");
  if (lowN_ >= 2) return trip(Flt::VbatLow, trNum(vb_, 2) + " V");
  if (hWd_.over(stat_.wdExpired, dt, 1.5f)) return trip(Flt::Watchdog, "entegre varsayılan ayarlara döndü");
  if (st_ != St::Rest && el_ > c.prot.hours * 3600) return trip(Flt::MaxTime);
  linkLost_ = linkUp_ || !wifiWanted() ? 0 : linkLost_ + dt;
  if (c.prot.linkStop && linkLost_ > c.prot.linkMin * 60) return trip(Flt::LinkLost);
}

void Engine::doCharge(float dt) {
  const Step& s = step();
  const Profile& p = run_.prof;
  const Config& c = run_.cfg;
  const float vt = s.v * p.cells;
  if (ph_ == 0) {
    if (!srcSet_) {
      srcSet_ = true;
      bq_.selectSource(c.in.src, stat_, true);
      return setPhase(0);
    }
    // Yükün kapandığı ve girişin hazır olduğu görülmeden şarja izin verilmez.
    if (phSec() < 0.5f || !fresh() || tStat_ < phAt_ + 200) return;
    if (rawAvg_ > 0.25f) { if (phSec() > 3) trip(Flt::LoadStuck, "paketi J3'ten ayır"); return; }
    if (!stat_.pg) { if (phSec() > 5) trip(Flt::VinLost); return; }
    if (vb_ >= vt + 0.005f * p.cells) {
      log(LogK::Info, "Paket zaten hedef geriliminde");
      return nextStep();
    }
    uint8_t bad = 0;
    bool comm = false;
    if (!bq_.apply(Bq25798::encode(p, c, s.v, s.i, s.it), bad, comm)) {
      if (comm && ++applyTry_ < 5) return;
      char b[24];
      snprintf(b, sizeof b, "REG%02X", bad);
      return trip(comm ? Flt::Watchdog : Flt::RegMismatch, b);
    }
    if (!bq_.enableCharge(true)) {
      if (++applyTry_ < 5) return;
      return trip(Flt::Watchdog, "şarj izni yazılamadı");
    }
    out_ = Out::Chg;
    for (auto& h : hist_) h.clear();
    b_.chgPin(true);
    return setPhase(1);
  }
  if (tStat_ < phAt_ + 1000) return;
  if (hVin_.over(!stat_.pg || !stat_.vbus, dt, 1)) return trip(Flt::VinLost);
  if (stat_.timerExpired) return trip(Flt::MaxTime, "BQ25798 şarj sayacı");
  if (hOvp_.over(stat_.vbatOvp, dt, 2)) return trip(Flt::VbatHigh, "BQ25798 aşırı gerilim koruması");
  if (stat_.chg == 7) {
    // Sıfırlanan entegre, varsayılan 1S ayarıyla da "bitti" der. Ayar ve gerilim doğrulanmadan kabul edilmez.
    uint8_t bad = 0;
    bool comm = false;
    if (!bq_.charging(Bq25798::encode(p, c, s.v, s.i, s.it), bad, comm)) {
      if (comm) return;
      char b[40];
      snprintf(b, sizeof b, "REG%02X şarj sırasında değişti", bad);
      return trip(Flt::RegMismatch, b);
    }
    if (!stat_.tsWarm && vb_ < vt - p.vrech / 1000.0f - 0.05f * p.cells) return trip(Flt::NoCharge, "hedef gerilime ulaşmadan bitti");
    return nextStep();
  }
  if (stat_.chg != 0) { hNoChg_.t = 0; return; }
  // CHG_STAT=0: şarj yürümüyor. Dolu paket, sıcaklık bölgesi veya gerçek hata olabilir.
  if (stat_.tsCool || stat_.tsWarm || stat_.tsCold || stat_.tsHot) {
    if (!jeitaLogged_) { jeitaLogged_ = true; log(LogK::Warn, "Sıcaklık bölgesi şarjı durdurdu, uygun sıcaklık bekleniyor"); }
    return;
  }
  if (hNoChg_.over(true, dt, 20)) {
    if (vb_ >= vt - p.vrech / 1000.0f - 0.03f) { log(LogK::Info, "Paket zaten dolu"); return nextStep(); }
    trip(Flt::NoCharge);
  }
}

void Engine::doDischarge(float dt) {
  const Step& s = step();
  const Config& c = run_.cfg;
  if (ph_ == 0) {
    // Şarjın gerçekten kapandığı entegreden okunmadan yük açılmaz.
    if (phSec() < 0.5f || !fresh() || tStat_ < phAt_ + 200) return;
    if (chgOffPending_ || (stat_.chg != 0 && stat_.chg != 7)) {
      if (phSec() > 4) trip(Flt::RegMismatch, "şarj kapanmadı");
      return;
    }
    if (vb_ <= cutoff()) { log(LogK::Info, "Paket zaten kesme geriliminde"); return nextStep(); }
    if (run_.prof.cells == 1 && !stat_.vbus && cutoff() > s.vc + 0.001f) log(LogK::Warn, "Güç girişi yokken 1S paket 3,30 V'ta kesilir. BQ25798 daha altını ölçemez");
    out_ = Out::Dis;
    for (auto& h : hist_) h.clear();
    integ_ = 0;
    cutN_ = 0;
    return setPhase(1);
  }
  if (cutN_ >= 3) return nextStep();

  const float R = c.dis.r + hw::kRsh, v = std::max(1.0f, vb_), ramp = c.dis.ramp > 0 ? std::min(1.0f, phSec() / c.dis.ramp) : 1;
  if (s.res) {
    duty_ = ramp;
  } else {
    // Direnç bilindiği için doluluk oranı önce hesaplanır, PI yalnız kalan farkı düzeltir.
    const float sp = std::min(s.i, c.dis.imax) * ramp, e = sp - il_, d0 = (sp + c.dis.kp * e + integ_) * R / v;
    if (!(d0 >= 1 && e > 0) && !(d0 <= 0 && e < 0)) integ_ = std::max(-0.6f * s.i - 0.1f, std::min(0.6f * s.i + 0.1f, integ_ + c.dis.ki * e * dt));
    duty_ = std::max(0.0f, std::min(1.0f, (sp + c.dis.kp * e + integ_) * R / v));
  }
  b_.pwm(duty_);

  if (il_ > 3.5f || hCur_.over(il_ > c.dis.imax * 1.2f + 0.1f, dt, 0.05f)) return trip(Flt::OverCur, trNum(il_, 2) + " A");
  if (hPow_.over(il_ * vb_ > c.dis.pmax * 1.25f, dt, 2)) return trip(Flt::OverCur, "yükte " + trNum(il_ * vb_, 0) + " W");
  const float expect = duty_ * v / R;
  if (hOpen_.over(expect > 0.05f && il_ < expect * 0.25f, dt, 3)) return trip(Flt::LoadOpen);
}

// ───────── Saniyelik işler ─────────

void Engine::second() {
  tSec_ += 1000;
  if (now_ - tSec_ > 3000) tSec_ = now_;
  maintain();
  fanLogic();
  publish();
}

void Engine::maintain() {
  const bool ok = fresh();
  if (ok != seen_) {
    seen_ = ok;
    dirty_ = true;
    if (!active()) log(ok ? LogK::Info : LogK::Warn, ok ? "BQ25798 bağlandı" : "BQ25798 yanıt vermiyor. Batarya veya güç girişi bağlı olmalı");
  }
  if (!ok) return;
  uint8_t bad = 0;
  bool comm = false;
  // Entegre sıfırlanırsa EN_CHG açık başlar. CE bacağı şarjı zaten tutar, bit de kapatılır.
  if (out_ != Out::Chg) chgOffPending_ = !bq_.enableCharge(false);
  if (active()) {
    // Sayaç yalnız ölçümler tazeyken sıfırlanır. Takılırsa entegre şarjı kendisi keser.
    if (!bq_.kick(run_.cfg)) bq_.kick(run_.cfg);
    if (st_ == St::Charge && ph_ == 1) {
      const Step& s = step();
      const bool same = bq_.charging(Bq25798::encode(run_.prof, run_.cfg, s.v, s.i, s.it), bad, comm);
      // Tek okumaya güvenme; üst üste iki kez farklıysa ayar gerçekten değişmiştir.
      driftN_ = same || comm || bad == 0x05 ? 0 : driftN_ + 1;
      if (driftN_ >= 2) {
        char b[40];
        snprintf(b, sizeof b, "REG%02X şarj sırasında değişti", bad);
        trip(Flt::RegMismatch, b);
      }
    }
    if (st_ != St::Charge && run_.cfg.in.src != "auto") bq_.selectSource(run_.cfg.in.src, stat_, false);
    return;
  }
  // Boştayken entegre, seçili paketin değerleriyle hazır tutulur. Şarj kapalıdır.
  bq_.selectSource(set_.cfg.in.src, stat_, false);
  const Profile& p = set_.prof();
  const auto r = Bq25798::encode(p, set_.cfg, p.vcell, p.ichg, p.iterm);
  if (!dirty_ && !bq_.matches(r, bad, comm) && !comm) dirty_ = true;
  if (dirty_ && now_ >= retryAt_) {
    if (bq_.apply(r, bad, comm)) {
      dirty_ = false;
      badLogged_ = 0xFF;
    } else {
      retryAt_ = now_ + 10000;
      if (!comm && badLogged_ != bad) {
        badLogged_ = bad;
        char b[64];
        snprintf(b, sizeof b, "BQ25798 REG%02X değerini kabul etmedi", bad);
        log(LogK::Warn, b);
      }
    }
  }
  bq_.kick(set_.cfg);
}

void Engine::fanLogic() {
  const auto& f = cfg().fan;
  const float pw = out_ == Out::Dis && std::isfinite(vb_) ? il_ * vb_ : 0;
  float t = -100;
  if (adcOk_) t = std::max(std::isfinite(adc_.tb) ? adc_.tb : -100, std::isfinite(adc_.td) ? adc_.td : -100);
  bool on;
  if (f.mode == "on") on = true;
  else if (f.mode == "off") on = false;
  else on = pw >= f.p || t > (fan_ ? f.off : f.on) || (fan_ && !active() && now_ < fanUntil_);
  if (on != fan_) b_.fan(on);
  fan_ = on;
}

void Engine::publish() {
  Tele t;
  const bool ok = adcOk_ && now_ - tAdc_ < 3000;
  t.n = ++n_;
  t.t = b_.epochMs();
  t.st = st_;
  t.flt = flt_;
  t.fan = fan_;
  if (hasRun()) {
    t.run = run_.id;
    t.loop = uint8_t(run_.loop);
    t.step = uint8_t(run_.step);
    t.el = float(el_);
    t.tot = float(tot_);
    t.mah = float(mah_);
    t.wh = float(wh_);
  }
  if (ok) {
    t.vb = secVN_ ? float(secV_ / secVN_) : vb_;
    t.vs = adc_.vsys;
    t.tb = cfg().cal[CalTb].apply(adc_.tb);
    t.td = adc_.td;
    t.v1 = adc_.v1;
    t.v2 = adc_.v2;
    if (stat_.vbus) { t.vin = adc_.vbus; t.iin = std::max(0.0f, adc_.ibus); t.src = uint8_t(bq_.source()); }
  }
  t.chg = st_ == St::Charge ? uint8_t(stat_.chg) : 0;
  if (out_ != Out::Off && secT_ > 0) t.ib = float(secI_ / secT_);
  t.d = duty_;
  secI_ = secT_ = secV_ = 0;
  secVN_ = 0;
  tele_ = t;
  const bool rec = active() && perN_ % std::max(1, run_.cfg.log.per) == 0;
  if (active()) perN_++;
  s_.sample(t, rec);
}

// ───────── Kalibrasyon ve tanılama ─────────

bool Engine::calRead(CalId c, float& raw, float& sd, int& n) const {
  const Hist& h = hist_[c];
  if (h.n < 8 || (c != CalIl && !fresh())) return false;
  double m = 0, q = 0;
  for (int i = 0; i < h.n; i++) m += h.v[i];
  m /= h.n;
  for (int i = 0; i < h.n; i++) q += (h.v[i] - m) * (h.v[i] - m);
  raw = float(m);
  sd = float(std::sqrt(q / (h.n - 1)));
  n = h.n;
  return true;
}

std::string Engine::regsJson() {
  static const uint8_t k8[] = {0x00, 0x05, 0x08, 0x09, 0x0A, 0x0D, 0x0E, 0x0F, 0x10, 0x11, 0x12, 0x13, 0x14, 0x16, 0x17, 0x18, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F, 0x20, 0x21, 0x48}, k16[] = {0x01, 0x03, 0x06};
  JOut o;
  char k[4], v[8];
  o.obj();
  for (uint8_t a : k8) {
    uint8_t x;
    if (!bq_.rd8(a, x)) return "";
    snprintf(k, sizeof k, "%02X", a);
    snprintf(v, sizeof v, "%02X", x);
    o.key(k).str(v);
  }
  for (uint8_t a : k16) {
    uint16_t x;
    if (!bq_.rd16(a, x)) return "";
    snprintf(k, sizeof k, "%02X", a);
    snprintf(v, sizeof v, "%04X", x);
    o.key(k).str(v);
  }
  o.endObj();
  return o.s;
}

}  // namespace btc
