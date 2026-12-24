// Denetim mantığının bilgisayar testleri. Çalıştırma: test\calistir.ps1
#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <memory>

#include "sim.h"
using namespace sim;

static int g_fail = 0, g_ok = 0;
#define CHECK(c, ...)                                             \
  do {                                                            \
    if (c) g_ok++;                                                \
    else { g_fail++; printf("  HATA %s:%d  %s  ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } \
  } while (0)

static std::string g_dir;
static void clean() {
  std::string r = g_dir + "/r";
  if (DIR* d = opendir(r.c_str())) {
    std::vector<std::string> n;
    while (dirent* e = readdir(d)) if (e->d_name[0] != '.') n.push_back(e->d_name);
    closedir(d);
    for (auto& x : n) remove((r + "/" + x).c_str());
  }
  remove((g_dir + "/ayar.json").c_str());
  remove((g_dir + "/paket.json").c_str());
}

struct Rig {
  SimBoard b;
  SimSys s{b};
  std::unique_ptr<App> a;
  explicit Rig(int cells = 3, float soc = 0.4f, bool keep = false) {
    if (!keep) clean();
    b.p.cells = cells;
    b.p.soc = soc;
    boot();
    if (!keep) profile(cells);
    run(3);
  }
  void boot() { a.reset(new App(b, s, g_dir)); a->begin(7200); }
  void profile(int n, const std::string& x = "") {
    Resp r = a->handle("PUT", "/api/profiles", "{\"active\":\"a\",\"profiles\":[{\"id\":\"a\",\"name\":\"Deneme\",\"cells\":" + std::to_string(n) + ",\"cap\":2200,\"ichg\":1,\"vcell\":4.2,\"iterm\":0.12,\"vcut\":3,\"idis\":1,\"tmax\":55,\"bms\":true" + x + "}]}");
    CHECK(r.code == 200, "%s", r.body.c_str());
  }
  void run(double sec, std::function<bool()> until = nullptr) {
    for (long i = 0, n = long(sec * 100); i < n; i++) {
      b.step(0.01f);
      a->tick();
      if (i % 10 == 0) a->recorder(b.t);
      if (until && until()) break;
    }
    a->recorder(b.t);
  }
  Tele t() { JVal j; Tele x; JParser::parse(a->handle("GET", "/api/state", "").body, j); const JVal& q = *j.get("t");
    x.vb = float(q.get("vb")->n); x.ib = float(q.get("ib")->n); x.mah = float(q.get("mah")->n); x.wh = float(q.get("wh")->n); x.loop = uint8_t(q.get("loop")->n); x.step = uint8_t(q.get("step")->n); x.fan = uint8_t(q.get("fan")->n); x.el = float(q.get("el")->n); x.src = uint8_t(q.get("src")->n); st = q.get("st")->s; flt = q.get("flt")->s; return x; }
  std::string st, flt;
  std::string state() { t(); return st; }
  std::string fault() { t(); return flt; }
  Resp cmd(const std::string& c) { return a->handle("POST", "/api/cmd", "{\"cmd\":\"" + c + "\"}"); }
  Resp start(const std::string& steps, const std::string& x = "") { return a->handle("POST", "/api/cmd", "{\"cmd\":\"start\",\"prog\":{\"name\":\"T\",\"loops\":1,\"wifi\":\"on\"" + x + ",\"steps\":[" + steps + "]}}"); }
  Resp cfg(const std::string& j) { return a->handle("PUT", "/api/config", j); }
  bool off() { return b.p.duty == 0 && !b.p.chgPin; }
  JVal runs() { JVal j; JParser::parse(a->handle("GET", "/api/runs", "").body, j); return j; }
  void end(const char* name) { CHECK(b.p.violations == 0, "%s: %s", name, b.p.why.c_str()); printf("%-46s tamam\n", name); }
};

static const char* CH = "{\"k\":\"charge\",\"v\":4.2,\"i\":1,\"it\":0.12}";
static const char* DS = "{\"k\":\"discharge\",\"mode\":\"cc\",\"i\":1,\"vc\":3}";
static const char* RS = "{\"k\":\"rest\",\"m\":1}";
#define J(a, b) (std::string(a) + "," + b)

static void capacity() {
  Rig r(3, 0.3f);
  CHECK(r.off(), "açılışta çıkış açık");
  CHECK(r.state() == "idle", "%s", r.st.c_str());
  Resp x = r.start(J(J(CH, RS), DS));
  CHECK(x.code == 200, "%s", x.body.c_str());
  r.run(5);
  CHECK(r.state() == "charge" && r.b.p.ichg > 0.95f, "st=%s i=%.2f", r.st.c_str(), r.b.p.ichg);
  double ah0 = 0;
  r.run(4 * 3600, [&] { return r.b.p.duty > 0; });
  ah0 = r.b.p.ahOut;
  CHECK(r.b.p.soc > 0.95f, "soc=%.3f", r.b.p.soc);
  r.run(10);
  CHECK(std::fabs(r.b.p.iload - 1) < 0.02f, "i=%.3f", r.b.p.iload);
  r.run(4 * 3600, [&] { return !r.a->testActive(); });
  Tele t = r.t();
  double got = (r.b.p.ahOut - ah0) * 1000;
  CHECK(r.st == "done", "%s %s", r.st.c_str(), r.flt.c_str());
  JVal L = r.runs();
  CHECK(L.a.size() == 1, "%zu kayıt", L.a.size());
  double m = L.a[0].get("mah")->n;
  CHECK(std::fabs(m - got) / got < 0.005, "kayıt %.1f gerçek %.1f mAh", m, got);
  CHECK(L.a[0].get("end")->s == "ok", "-");
  CHECK(std::fabs(L.a[0].get("i")->n - 1) < 0.01, "ort=%.3f", L.a[0].get("i")->n);
  CHECK(r.b.p.vbat / 3 > 2.95f, "v=%.2f", r.b.p.vbat);
  // CSV: başlık, sütun sayısı, artan numara
  Resp f = r.a->handle("GET", "/api/runs/" + L.a[0].get("id")->s + ".csv", "");
  std::string txt;
  CHECK(f.code == 200 && readFile(f.file, txt, 50000000) && txt.size() == f.len, "csv");
  CHECK(txt.compare(0, strlen(kCsvHead), kCsvHead) == 0, "başlık");
  size_t rows = std::count(txt.begin(), txt.end(), '\n') - 1;
  double dur = L.a[0].get("dur")->n;
  CHECK(rows >= dur * 0.99 && rows <= dur + 5, "satır %zu süre %.0f", rows, dur);
  (void)t;
  r.end("Kapasite testi, 3S");
}

static void regulation() {
  for (int n : {1, 4})
    for (float kp : {0.0f, 0.4f, 0.8f})
      for (float ki : {0.1f, 2.0f, 20.0f}) {
        Rig r(n, 0.9f);
        r.b.p.rload = 9.0f;  // Ayarda 8,2 yazıyor: gerçek direnç ısınınca değişir
        char c[120];
        snprintf(c, sizeof c, "{\"dis\":{\"kp\":%.2f,\"ki\":%.2f,\"ramp\":1}}", kp, ki);
        r.cfg(c);
        const float i = n == 1 ? 0.3f : 1.0f;
        snprintf(c, sizeof c, "{\"k\":\"discharge\",\"mode\":\"cc\",\"i\":%.1f,\"vc\":3}", i);
        CHECK(r.start(c).code == 200, "-");
        float pk = 0;
        r.run(60, [&] { pk = std::max(pk, r.b.p.iload); return false; });
        float lo = 9, hi = 0;
        r.run(5, [&] { lo = std::min(lo, r.b.p.iload); hi = std::max(hi, r.b.p.iload); return false; });
        CHECK(pk < i * 1.12f, "%dS kp=%.1f ki=%.1f tepe %.3f", n, kp, ki, pk);
        CHECK(std::fabs((lo + hi) / 2 - i) < i * 0.03f && hi - lo < i * 0.06f, "%dS kp=%.1f ki=%.1f %.3f..%.3f", n, kp, ki, lo, hi);
        CHECK(r.b.p.violations == 0, "%s", r.b.p.why.c_str());
      }
  printf("%-46s tamam\n", "Akım denetimi, 1S ve 4S, uç kazançlar");
}

static void gates() {
  auto no = [](Rig& r, const std::string& p, const char* part) {
    Resp x = r.start(p);
    CHECK(x.code == 409 && x.body.find(part) != std::string::npos, "%d '%s' beklenen '%s'", x.code, x.body.c_str(), part);
    CHECK(r.off(), "çıkış açık");
  };
  { Rig r(3); r.profile(3, ",\"bms\":false"); r.run(3); no(r, DS, "BMS"); }
  { Rig r(3); r.a->handle("PUT", "/api/profiles", "{\"profiles\":[{\"id\":\"b\",\"cells\":3}]}"); no(r, DS, "BMS"); }
  { Rig r(3); r.profile(4); r.run(3); r.b.p.soc = 0.02f; r.run(3); no(r, DS, "uymuyor"); }
  { Rig r(3); r.profile(1); r.b.allowWrongCells = true; r.run(3); no(r, CH, "uymuyor"); }
  { Rig r(3); r.b.p.ntc = false; r.run(3); no(r, DS, "NTC"); }
  { Rig r(3); r.b.p.tb = 60; r.run(3); no(r, DS, "sıcaklığı"); }
  { Rig r(3); r.b.p.tb = -5; r.run(3); no(r, DS, "sıcaklığı"); }
  { Rig r(3); r.b.p.vin1 = 0; r.run(3); no(r, CH, "Güç girişi yok"); CHECK(r.start(DS).code == 200, "girişsiz deşarj"); }
  { Rig r(1); r.b.p.bat = false; r.run(3); no(r, CH, "Batarya görünmüyor"); }
  { Rig r(4, 0.9f); r.cfg("{\"dis\":{\"imax\":1.5}}"); no(r, "{\"k\":\"discharge\",\"mode\":\"cc\",\"i\":1.8,\"vc\":3}", "sınırını"); no(r, "{\"k\":\"discharge\",\"mode\":\"res\",\"vc\":3}", "sınırını"); }
  { Rig r(4, 0.9f); r.cfg("{\"dis\":{\"imax\":2.5,\"pmax\":10}}"); no(r, "{\"k\":\"discharge\",\"mode\":\"cc\",\"i\":1.5,\"vc\":3}", "W oluşur"); }
  { Rig r(3); r.b.p.q8Stuck = true; r.run(1); Resp x = r.start(DS); CHECK(x.code == 409, "-"); r.run(3); CHECK(r.fault() == "load_stuck", "%s", r.flt.c_str()); r.b.p.q8Stuck = false; r.run(2); r.cmd("ack"); r.run(2); CHECK(r.state() == "idle", "-"); }
  { Rig r(3); r.s.freeB = 1000; r.run(61); no(r, DS, "Kayıt alanı dolu"); }
  { Rig r(3); CHECK(r.start(DS).code == 200, "-"); no(r, DS, "Başka bir test"); std::string w; CHECK(!r.a->beginOta(w), "testte OTA"); r.cmd("stop"); CHECK(r.a->beginOta(w), "-"); Resp x = r.start(DS); CHECK(x.code == 409 && r.off(), "OTA sırasında test"); }
  { Rig r(3); r.b.p.vin1 = 0; r.b.p.bat = false; r.run(5); no(r, DS, "okunamıyor"); }
  printf("%-46s tamam\n", "Başlatma koşulları");
}

static void faults() {
  struct F { const char* name; bool chg; std::function<void(Rig&)> f; const char* code; double sec; };
  std::vector<F> L = {
      {"NTC kopar", false, [](Rig& r) { r.b.p.ntc = false; }, "ntc_open", 2.5},
      {"NTC kopar", true, [](Rig& r) { r.b.p.ntc = false; }, "ntc_open", 2.5},
      {"batarya ısınır", false, [](Rig& r) { r.b.p.tb = 57; }, "over_temp", 3.5},
      {"batarya ısınır", true, [](Rig& r) { r.b.p.tb = 57; }, "over_temp", 3.5},
      {"batarya soğur", false, [](Rig& r) { r.b.p.tb = -4; }, "too_cold", 3.5},
      {"entegre ısınır", true, [](Rig& r) { r.b.p.td = 110; }, "die_temp", 3.5},
      {"batarya çıkar", false, [](Rig& r) { r.b.p.bat = false; }, "vbat_low", 2},
      {"giriş kesilir", true, [](Rig& r) { r.b.p.vin1 = 0; }, "vin_lost", 2.5},
      {"yük kopar", false, [](Rig& r) { r.b.p.loadOn = false; }, "load_open", 4.5},
      {"yük kısa devre", false, [](Rig& r) { r.b.p.rload = 0.5f; }, "over_cur", 0.2},
      {"I2C susar", false, [](Rig& r) { r.b.p.i2cDead = true; }, "watchdog", 4},
      {"I2C susar", true, [](Rig& r) { r.b.p.i2cDead = true; }, "watchdog", 4},
      {"entegre sıfırlanır", true, [](Rig& r) { r.b.allowWrongCells = true; r.b.bq.por(); }, "reg_mismatch", 4},
      {"entegre şarjı kapatır", true, [](Rig& r) { r.b.bq.r[0x0F] = 0x82; }, "reg_mismatch", 3.5},
      {"hücre gerilimi yüksek", false, [](Rig& r) { r.b.p.soc = 1.3f; r.b.p.violations = -100000; }, "vbat_high", 3},
      {"şarj sayacı dolar", true, [](Rig& r) { r.b.bq.timerExp = true; }, "max_time", 2},
      {"akım ölçümü bozulur", false, [](Rig& r) { r.b.p.shuntGain = NAN; }, "over_cur", 0.2},
  };
  for (auto& f : L) {
    Rig r(3, 0.5f);
    Resp x = r.start(f.chg ? CH : DS);
    CHECK(x.code == 200, "%s", x.body.c_str());
    r.run(20);
    CHECK(f.chg ? r.b.p.ichg > 0.9f : r.b.p.iload > 0.95f, "%s: test yürümüyor", f.name);
    f.f(r);
    double t0 = r.b.p.t;
    r.run(f.sec + 5, [&] { return r.off(); });
    CHECK(r.off() && r.b.p.t - t0 <= f.sec, "%s: %.2f sn, kapalı=%d", f.name, r.b.p.t - t0, r.off());
    r.run(0.2);
    CHECK(r.state() == "fault", "%s: %s", f.name, r.st.c_str());
    if (*f.code) CHECK(r.flt == f.code, "%s: %s beklenen %s", f.name, r.flt.c_str(), f.code);
    r.run(30);
    CHECK(r.off(), "%s: sonra açıldı", f.name);
    JVal L2 = r.runs();
    CHECK(L2.a.size() == 1 && L2.a[0].get("end")->s == "fault", "%s: kayıt yok", f.name);
    if (r.b.p.violations > 0) CHECK(false, "%s: %s", f.name, r.b.p.why.c_str());
  }
  printf("%-46s tamam\n", "Arızalarda kapanma, 17 senaryo");
}

static void hang() {
  // ESP32 donarsa BQ25798 gözetim sayacı şarjı kesmeli
  Rig r(3, 0.5f);
  CHECK(r.start(CH).code == 200, "-");
  r.run(20);
  CHECK(r.b.p.ichg > 0.9f, "-");
  for (int i = 0; i < 4500; i++) r.b.step(0.01f);
  CHECK(r.b.p.ichg == 0, "donmada şarj sürüyor: %.2f A", r.b.p.ichg);
  r.run(3);
  CHECK(r.state() == "fault" && r.off(), "%s", r.st.c_str());
  r.end("ESP32 donması");
}

static void glitches() {
  // Tek tük I2C hatası testi bozmamalı: işlemlerin %2'si başarısız
  Rig r(3, 0.80f);
  r.b.p.i2cErr = 0.02f;
  CHECK(r.start(J(J(CH, RS), DS)).code == 200, "-");
  r.run(5 * 3600, [&] { return !r.a->testActive(); });
  CHECK(r.state() == "done", "%s %s", r.st.c_str(), r.flt.c_str());
  r.end("Tek tük I2C hataları");
}

static void flow() {
  {
    Rig r(3, 0.5f);
    r.start(J(J(DS, CH), DS));
    r.run(15);
    Tele a = r.t();
    CHECK(a.mah > 2, "%.2f", a.mah);
    CHECK(r.cmd("pause").code == 200 && r.off(), "-");
    r.run(20);
    Tele b = r.t();
    CHECK(r.st == "paused" && std::fabs(b.mah - a.mah) < 0.3f, "%.2f %.2f", a.mah, b.mah);
    CHECK(r.cmd("resume").code == 200, "-");
    r.run(10);
    CHECK(r.t().mah > b.mah + 1 && r.st == "discharge", "-");
    // Yükten doğrudan şarja: aralık bırakılmalı
    CHECK(r.cmd("skip").code == 200, "-");
    CHECK(r.off(), "geçişte çıkış açık");
    r.run(5);
    CHECK(r.state() == "charge" && r.b.p.chgPin, "%s", r.st.c_str());
    r.cmd("skip");
    r.run(5);
    CHECK(r.state() == "discharge" && r.b.p.duty > 0, "%s", r.st.c_str());
    CHECK(r.cmd("stop").code == 200 && r.off(), "stop");
    CHECK(r.state() == "idle", "-");
    r.run(1);
    CHECK(r.runs().a.size() == 1 && r.runs().a[0].get("end")->s == "stop", "-");
    CHECK(r.cmd("stop").code == 200, "boşta stop");
    CHECK(r.cmd("resume").code == 409 && r.cmd("skip").code == 409 && r.cmd("pause").code == 409, "-");
    r.end("Duraklat, sürdür, atla, durdur");
  }
  {
    Rig r(3, 0.12f);
    r.start(DS, ",\"loops\":3,\"wifi\":\"alt\"");
    std::string pat;
    int last = -1;
    for (int k = 0; k < 3 && r.a->testActive(); k++) {
      r.run(3);
      int lp = r.t().loop;
      if (lp != last) { last = lp; pat += r.a->wifiWanted() ? 'A' : 'K'; }
      r.b.p.soc = 0.02f;
      r.run(60, [&] { return !r.a->testActive() || r.t().loop != lp; });
      r.b.p.soc = 0.12f;
    }
    CHECK(pat == "AKA", "%s", pat.c_str());
    r.run(1);
    CHECK(r.a->wifiWanted(), "bitince Wi-Fi açılmalı");
    JVal L = r.runs();
    CHECK(L.a.size() == 3, "%zu", L.a.size());
    CHECK(L.a.size() == 3 && !L.a[1].get("wifi")->b && L.a[0].get("wifi")->b, "-");
    r.end("Turlar ve dönüşümlü Wi-Fi");
  }
  {
    Rig r(3, 0.99f);
    r.start(J(CH, RS));
    r.run(600, [&] { return r.state() == "rest"; });
    CHECK(r.st == "rest", "dolu paket %s %s", r.st.c_str(), r.flt.c_str());
    r.run(70);
    CHECK(r.state() == "done", "%s", r.st.c_str());
    CHECK(r.runs().a[0].get("mah")->type == JVal::Null, "yalnız şarj kaydında kapasite olmamalı");
    r.end("Dolu paketi şarj");
  }
  {
    Rig r(1, 0.3f);
    r.b.p.vin1 = 0;
    r.run(3);
    CHECK(r.start("{\"k\":\"discharge\",\"mode\":\"cc\",\"i\":0.3,\"vc\":2.8}").code == 200, "-");
    r.run(4 * 3600, [&] { return !r.a->testActive(); });
    CHECK(r.state() == "done", "%s %s", r.st.c_str(), r.flt.c_str());
    CHECK(r.b.p.vbat > 3.25f, "girişsiz 1S %.2f V'a indi", r.b.p.vbat);
    r.end("Girişsiz 1S kesme gerilimi");
  }
  {
    Rig r(3, 0.5f);
    r.cfg("{\"prot\":{\"link\":\"stop\",\"linkMin\":1}}");
    r.start(DS);
    r.a->setLink(false);
    r.run(50);
    CHECK(r.state() == "discharge", "-");
    r.run(20);
    CHECK(r.fault() == "link_lost" && r.off(), "%s", r.flt.c_str());
    r.end("Tarayıcı bağlantısı sınırı");
  }
  {
    Rig r(3, 0.5f);
    r.b.p.vin1 = 0; r.b.p.vin2 = 15;
    r.cfg("{\"in\":{\"src\":\"j1\"}}");
    r.run(3);
    CHECK(r.start(CH).code == 409, "J1 seçiliyken J2 ile şarj");
    r.b.p.vin1 = 15;
    r.run(3);
    CHECK(r.t().src == 1, "src=%d", r.t().src);
    r.cfg("{\"in\":{\"src\":\"j2\"}}");
    r.run(3);
    CHECK(r.t().src == 2, "src=%d", r.t().src);
    CHECK(r.start(CH).code == 200, "-");
    r.run(10);
    CHECK(r.b.p.ichg > 0.9f && r.t().src == 2, "-");
    r.end("Giriş seçimi J1/J2");
  }
  {
    // Test, başladığı andaki ayarla sürer; paket sınırını aşan adım kısılır
    Rig r(3, 0.5f);
    r.profile(3, ",\"vcell\":4.1,\"ichg\":0.5");
    r.run(2);
    r.start("{\"k\":\"charge\",\"v\":4.2,\"i\":3,\"it\":0.12}");
    r.run(10);
    CHECK(r.b.bq.r16(1) == 1230, "vreg=%d", r.b.bq.r16(1));
    CHECK(r.b.bq.r16(3) == 50, "ichg=%d", r.b.bq.r16(3));
    r.profile(4, ",\"ichg\":3");
    r.run(5);
    CHECK((r.b.bq.r[0x0A] >> 6) == 2 && r.b.bq.r16(3) == 50, "sürerken ayar değişti");
    r.cmd("stop");
    r.run(3);
    CHECK((r.b.bq.r[0x0A] >> 6) == 3 && r.b.bq.r16(1) == 1680, "durunca yeni paket yazılmalı");
    r.end("Ayarın test boyunca sabit kalması");
  }
}

static void power() {
  Rig r(3, 0.5f);
  r.start(DS);
  r.run(120);
  Tele t = r.t();
  r.a->recorder(r.b.t + 20000);
  r.b.p.duty = 0;
  r.b.p.chgPin = false;
  r.boot();  // Enerji kesildi, kart yeniden açıldı
  r.run(5);
  CHECK(r.state() == "idle" && r.off(), "test kendiliğinden sürdü: %s", r.st.c_str());
  JVal L = r.runs();
  CHECK(L.a.size() == 1 && L.a[0].get("end")->s == "fault", "-");
  CHECK(std::fabs(L.a[0].get("mah")->n - t.mah) < 5, "%.1f %.1f", L.a[0].get("mah")->n, t.mah);
  CHECK(r.a->settings().prof().cells == 3, "paket ayarı kayboldu");
  Resp x = r.start(DS);
  CHECK(x.code == 200, "%s", x.body.c_str());
  r.run(3);
  r.cmd("stop");
  r.run(1);
  L = r.runs();
  CHECK(L.a.size() == 2 && L.a[0].get("id")->s != L.a[1].get("id")->s, "-");
  CHECK(r.a->handle("DELETE", "/api/runs/" + L.a[1].get("id")->s, "").code == 200 && r.runs().a.size() == 1, "-");
  CHECK(r.a->handle("GET", "/api/runs/../ayar.json", "").code == 404, "yol dışına çıkma");
  r.end("Enerji kesintisi ve kayıtlar");
}

static void stream() {
  Rig r(3, 0.5f);
  auto ids = [](const std::string& s) { std::vector<long> v; for (size_t p = 0; (p = s.find("\nid: ", p)) != std::string::npos; p += 5) v.push_back(atol(s.c_str() + p + 5)); return v; };
  SseCur c = r.a->sseOpen(0);
  r.run(10);
  auto a = ids(r.a->sse(c, 1000000));
  CHECK(a.size() >= 10, "%zu", a.size());
  long last = a.back();
  r.run(300);  // Bağlantı koptu
  c = r.a->sseOpen(uint32_t(last));
  std::string all;
  for (int k = 0; k < 500; k++) { std::string s = r.a->sse(c, 2000); if (s.empty()) break; all += s; }
  CHECK(all.find("event: state") == 0, "yeniden bağlanınca durum okunmalı");
  auto b = ids(all);
  bool seq = !b.empty() && b.front() == last + 1;
  for (size_t i = 1; i < b.size(); i++) seq &= b[i] == b[i - 1] + 1;
  CHECK(seq && b.size() >= 299, "%zu kayıt, ilk %ld son %ld", b.size(), b.empty() ? 0 : b.front(), last);
  c = r.a->sseOpen(999999);  // Kart yeniden açılmış, tarayıcının numarası ileride
  r.run(3);
  CHECK(!r.a->sse(c, 1000000).empty(), "-");
  r.cfg("{\"net\":{\"tx\":5}}");
  c = r.a->sseOpen(0);
  r.a->sse(c, 1000000);
  int bursts = 0;
  for (int k = 0; k < 20; k++) { r.run(1); if (ids(r.a->sse(c, 1000000)).size() >= 4) bursts++; }
  CHECK(bursts >= 3 && bursts <= 5, "%d", bursts);
  r.end("Eksik ölçümlerin yeniden gönderimi");
}

static void input() {
  Rig r(3, 0.5f);
  auto cfgv = [&](const char* sec, const char* k) { JVal j; JParser::parse(r.a->handle("GET", "/api/state", "").body, j); return *j.get("cfg")->get(sec)->get(k); };
  r.cfg("{\"in\":{\"iin\":99,\"src\":\"xx\"},\"chg\":{\"wd\":0},\"dis\":{\"imax\":50,\"kp\":10},\"prot\":{\"tdie\":500}}");
  CHECK(cfgv("in", "iin").n == 3 && cfgv("in", "src").s == "auto", "-");
  CHECK(cfgv("chg", "wd").n == 3, "gözetim kapatılabildi");
  CHECK(cfgv("dis", "imax").n == 2.5 && cfgv("prot", "tdie").n == 120, "-");
  CHECK(r.cfg("{\"net\":{\"apPass\":\"123\"}}").code == 400, "-");
  CHECK(r.cfg("{\"net\":{\"mode\":\"sta\"}}").code == 400, "-");
  CHECK(r.cfg("{\"cal\":{\"vb\":{\"g\":2,\"o\":0}}}").code == 400, "aşırı kalibrasyon");
  CHECK(r.cfg("{\"net\":{\"pass\":\"gizli-parola\",\"ssid\":\"ev\"}}").code == 200, "-");
  CHECK(r.a->handle("GET", "/api/state", "").body.find("gizli") == std::string::npos, "parola dışarı verildi");
  CHECK(r.a->settings().cfg.net.pass == "gizli-parola", "-");
  r.cfg("{\"net\":{\"pass\":\"\"}}");
  CHECK(r.a->settings().cfg.net.pass == "gizli-parola", "boş parola eskisini sildi");
  CHECK(r.a->handle("PUT", "/api/profiles", "{\"profiles\":[{\"id\":\"a\",\"cells\":2.5}]}").code == 400, "-");
  CHECK(r.a->handle("PUT", "/api/profiles", "{\"profiles\":[]}").code == 400, "-");
  CHECK(r.start("{\"k\":\"discharge\",\"mode\":\"cc\",\"i\":-5,\"vc\":0}").code == 200, "-");
  r.run(5);
  CHECK(r.b.p.iload < 0.2f, "%.2f", r.b.p.iload);
  r.cmd("stop");
  // Rastgele bozulmuş istekler çökme veya çıkış açma yapmamalı
  std::mt19937 g(3);
  std::string base = "{\"cmd\":\"start\",\"prog\":{\"name\":\"T\\u00e7\",\"loops\":2,\"steps\":[" + J(CH, DS) + "]},\"in\":{\"iin\":1e3},\"profiles\":[{\"id\":\"q\",\"cells\":3}]}";
  for (int k = 0; k < 40000; k++) {
    std::string s = base;
    for (int m = g() % 5 + 1; m--;) {
      size_t p = g() % s.size();
      switch (g() % 3) { case 0: s[p] = char(g()); break; case 1: s.erase(p, g() % 8); break; default: s.insert(p, s.substr(g() % s.size(), g() % 10)); }
      if (s.empty()) s = "{";
    }
    const char* P[] = {"/api/cmd", "/api/config", "/api/profiles"};
    int q = g() % 3;
    r.a->handle(q ? "PUT" : "POST", P[q], s);
    if (k % 50 == 0) { r.a->handle("POST", "/api/cmd", "{\"cmd\":\"stop\"}"); r.run(0.05); }
  }
  r.cmd("stop");
  CHECK(r.off(), "-");
  r.b.p.violations = 0;
  printf("%-46s tamam\n", "Gelen değerlerin denetimi, 40.000 bozuk istek");
}

static void random(int from, int to) {
  // Rastgele komut ve arıza: şarj/deşarj birlikte açılmamalı, hata ve boşta çıkış kapalı kalmalı
  long hours = 0;
  int started = 0;
  for (int k = from; k < to; k++) {
    std::mt19937 g(1000 + k);
    int n = g() % 4 + 1;
    Rig r(n, (g() % 90 + 5) / 100.0f);
    r.cfg("{\"dis\":{\"imax\":2.5,\"pmax\":45}}");
    for (int e = 0; e < 60; e++) {
      switch (g() % 16) {
        case 0: case 1: case 2: { const char* S[] = {CH, DS, RS}; if (r.start(J(J(S[g() % 3], S[g() % 3]), S[g() % 3]), ",\"loops\":2").code == 200) started++; break; }
        case 3: r.cmd("pause"); break;
        case 4: case 5: r.cmd("resume"); break;
        case 6: r.cmd("skip"); break;
        case 7: r.cmd("stop"); break;
        case 8: r.cmd("ack"); break;
        case 9: r.b.p.ntc = g() % 4; break;
        case 10: r.b.p.vin1 = g() % 3 ? 15 : 0; break;
        case 11: r.b.p.i2cDead = g() % 5 == 0; break;
        case 12: r.b.p.tb = g() % 5 ? 25 : 58; break;
        case 13: r.b.p.loadOn = g() % 5; break;
        case 14: if (g() % 4 == 0) { r.b.allowWrongCells = true; r.b.bq.por(); r.b.allowWrongCells = true; } break;
        default: r.b.p.vin2 = g() % 3 ? 0 : 12;
      }
      r.run(g() % 90 + 1, [&] { bool act = r.a->testActive(); if (!act && !r.off()) { CHECK(false, "test yokken çıkış açık"); return true; } return false; });
    }
    CHECK(r.b.p.violations == 0, "tohum %d: %s", k, r.b.p.why.c_str());
    hours += long(r.b.p.t);
  }
  printf("%-46s tamam (%d test, %ld saat)\n", "Rastgele komut ve arızalar", started, hours / 3600);
}

int main(int c, char** v) {
  // Gruplar birbirinden bağımsızdır, calistir.ps1 hepsini aynı anda çalıştırır.
  g_dir = c > 1 ? v[1] : "veri";
  const int only = c > 2 ? atoi(v[2]) : -1;
  const std::vector<std::function<void()>> G = {capacity, regulation, gates, faults, [] { hang(); power(); stream(); glitches(); }, flow, input,
                                                [] { random(0, 15); }, [] { random(15, 30); }, [] { random(30, 45); }, [] { random(45, 60); }};
  if (only >= int(G.size())) return 2;
  mkdir(g_dir.c_str());
  mkdir((g_dir + "/r").c_str());
  for (size_t k = 0; k < G.size(); k++)
    if (only < 0 || only == int(k)) G[k]();
  clean();
  printf("%d denetim geçti, %d hata\n", g_ok, g_fail);
  return g_fail ? 1 : 0;
}
