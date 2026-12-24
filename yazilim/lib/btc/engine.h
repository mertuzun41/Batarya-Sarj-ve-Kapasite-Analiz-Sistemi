// Test motoru: program akışı, akım denetimi ve korumalar.
// Donanıma yalnız Board ve I2cBus üzerinden erişir. Kartta 10 ms'de bir tick() çağrılır.
// Kilit içermez; çağıran taraf bütün çağrıları tek kilit altında yapar.
#pragma once
#include <functional>

#include "bq25798.h"

namespace btc {

struct Board {
  virtual ~Board() {}
  virtual I2cBus& i2c() = 0;
  virtual void chgPin(bool on) = 0;   // GPIO12, yüksek = şarja izin
  virtual void pwm(float duty) = 0;   // GPIO4, 0..1
  virtual void pwmFreq(float khz) = 0;
  virtual void fan(bool on) = 0;      // GPIO5
  virtual float shuntA() = 0;         // R34 akımı, düzeltmesiz, son birkaç ms'nin ortalaması
  virtual uint64_t ms() = 0;          // Açılıştan beri
  virtual uint64_t epochMs() = 0;     // Takvim zamanı
};

enum class St : uint8_t { Idle, Charge, Discharge, Rest, Paused, Done, Fault };
const char* stKey(St s);

enum class Flt : uint8_t { None, NtcOpen, OverTemp, TooCold, DieTemp, VbatLow, VbatHigh, VinLost, OverCur, LoadOpen, LoadStuck, Watchdog, MaxTime, LinkLost, RegMismatch, NoCharge };
const char* fltKey(Flt f);
const char* fltText(Flt f);

struct Tele {
  uint32_t n = 0;
  uint64_t t = 0;
  uint32_t run = 0;
  St st = St::Idle;
  uint8_t chg = 0, loop = 0, step = 0, src = 0, fan = 0;
  Flt flt = Flt::None;
  float el = 0, tot = 0, vb = NAN, ib = 0, vin = 0, iin = 0, v1 = 0, v2 = 0, vs = NAN, tb = NAN, td = NAN, d = 0, mah = 0, wh = 0;
};

struct RunMeta {
  uint32_t id = 0;
  uint64_t t0 = 0;
  std::string name, prof, end = "run";  // run: sürüyor. Açılışta böyle kalan kayıt enerji kesintisidir.
  int cells = 1;
  float cap = 0, mah = NAN, wh = NAN, i = NAN, dur = 0;  // mah NaN: turda deşarj yok
  bool wifi = true;
};

struct RunInfo {
  uint32_t id = 0;
  uint64_t t0 = 0;
  Program prog;
  Profile prof;
  Config cfg;
  int step = 0, loop = 0;
};

enum class LogK : uint8_t { Info, Warn, Err };

// Motorun dışarıya bildirdikleri. Kartta bunlar kuyruğa yazılır, motoru bekletmez.
struct Sink {
  virtual ~Sink() {}
  virtual uint32_t nextRunId() = 0;
  virtual bool canRecord(std::string& why) = 0;
  virtual void sample(const Tele& t, bool record) = 0;  // Saniyede bir
  virtual void runStart(const RunMeta& m) = 0;
  virtual void runEnd(const RunMeta& m) = 0;
  virtual void log(LogK k, const std::string& m) = 0;
  virtual void changed() = 0;  // /api/state değişti
};

class Engine {
 public:
  Engine(Board& b, Sink& s);
  void begin(const Settings& s);  // Çıkışları kapatır
  void tick();

  void setSettings(const Settings& s);
  const Settings& settings() const { return set_; }

  // Boş dönerse başladı, yoksa neden başlamadığı.
  std::string start(const Program& p);
  void stop(const char* why = "Test durduruldu");
  std::string pause();
  std::string resume();
  std::string skip();
  void ack();

  bool active() const { return st_ == St::Charge || st_ == St::Discharge || st_ == St::Rest || st_ == St::Paused; }
  bool hasRun() const { return st_ != St::Idle && run_.id != 0; }
  const RunInfo& run() const { return run_; }
  const Tele& last() const { return tele_; }
  St state() const { return st_; }
  bool wifiWanted() const;
  void setLink(bool up) { linkUp_ = up; }
  void setBusy(bool b) { busy_ = b; }  // Yazılım yüklenirken test başlatılmaz

  bool calRead(CalId c, float& raw, float& sd, int& n) const;
  std::string regsJson();  // Boş: entegre yanıt vermiyor
  bool outputsOff() const { return out_ == Out::Off; }

 private:
  enum class Out : uint8_t { Off, Chg, Dis };
  struct Hold {  // Koşul kesintisiz sürdüğü süreyi sayar
    float t = 0;
    bool over(bool c, float dt, float lim) { t = c ? t + dt : 0; return t >= lim; }
  };
  struct Hist {
    float v[64];
    int n = 0, i = 0;
    void add(float x) { v[i] = x; i = (i + 1) % 64; if (n < 64) n++; }
    void clear() { n = i = 0; }
  };

  Board& b_;
  Sink& s_;
  Bq25798 bq_;
  Settings set_;
  RunInfo run_;
  Tele tele_;

  St st_ = St::Idle, was_ = St::Idle;
  Out out_ = Out::Off;
  Flt flt_ = Flt::None;
  uint64_t now_ = 0, lastTick_ = 0, tAdc_ = 0, tStat_ = 0, tPollA_ = 0, tPollS_ = 0, tSec_ = 0, phAt_ = 0, tOffTry_ = 0;
  BqAdc adc_;
  BqStatus stat_;
  bool adcOk_ = false, busy_ = false, linkUp_ = true, chgOffPending_ = true, dirty_ = true, seen_ = false, fan_ = false;
  uint8_t badLogged_ = 0;
  uint64_t retryAt_ = 0, fanUntil_ = 0;

  int ph_ = 0, applyTry_ = 0, driftN_ = 0;
  bool jeitaLogged_ = false, srcSet_ = false;
  float vb_ = NAN, il_ = 0, rawAvg_ = 0, integ_ = 0, duty_ = 0;
  double el_ = 0, tot_ = 0, mah_ = 0, wh_ = 0, onT_ = 0;  // onT_: adımda akım geçen süre
  float linkLost_ = 0;
  int cutN_ = 0, lowN_ = 0, highN_ = 0;
  Hold hNtc_, hHot_, hCold_, hDie_, hOvp_, hWd_, hVin_, hCur_, hPow_, hOpen_, hStuck_, hNoChg_;
  RunMeta meta_;
  double secI_ = 0, secT_ = 0, secV_ = 0;
  int secVN_ = 0, perN_ = 0;
  uint32_t n_ = 0;
  Hist hist_[CalCount];
  float il100_ = 0;
  int il100N_ = 0;

  const Config& cfg() const { return hasRun() ? run_.cfg : set_.cfg; }
  const Step& step() const { return run_.prog.steps[run_.step]; }
  void allOff();
  void trip(Flt f, const std::string& extra = "");
  void enter();
  void nextStep();
  void newLoopMeta();
  void finishRun(const char* end);
  void saveDischarge();
  void setPhase(int p) { ph_ = p; phAt_ = now_; }
  float phSec() const { return (now_ - phAt_) / 1000.0f; }
  void doCharge(float dt);
  void doDischarge(float dt);
  void protections(float dt);
  void onAdc();
  void second();
  void maintain();
  void fanLogic();
  void publish();
  float cutoff() const;
  bool fresh() const { return adcOk_ && now_ - tAdc_ < 3000 && stat_.ok && now_ - tStat_ < 2000; }
  void log(LogK k, const std::string& m) { s_.log(k, m); }
};

std::string teleJson(const Tele& t);
std::string teleCsv(const Tele& t);
extern const char* const kCsvHead;

// Virgüllü ondalıkla biçimler: olay metinleri Türkçe.
std::string trNum(float v, int dec);

}  // namespace btc
