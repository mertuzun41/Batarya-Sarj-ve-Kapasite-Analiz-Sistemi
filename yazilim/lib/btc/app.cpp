#include "app.h"

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>

#ifdef _WIN32
#include <io.h>
#define fsync _commit
#define MKDIR(p) mkdir(p)
#else
#define MKDIR(p) mkdir(p, 0775)
#endif

namespace btc {

const char* const kFwVersion = "1.0.0";

namespace {
constexpr uint32_t kMinFreeKb = 300, kStopFreeKb = 64;
constexpr size_t kMaxRuns = 400;

Resp err(int code, const std::string& m) {
  Resp r;
  r.code = code;
  r.body = m;
  return r;
}
Resp json(std::string&& s) {
  Resp r;
  r.type = "application/json";
  r.body = std::move(s);
  return r;
}
Resp okJson() { return json("{}"); }
const char* logKey(LogK k) { return k == LogK::Info ? "info" : k == LogK::Warn ? "warn" : "err"; }
}  // namespace

bool readFile(const std::string& path, std::string& out, size_t maxBytes) {
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return false;
  out.clear();
  char b[512];
  size_t n;
  while ((n = fread(b, 1, sizeof b, f)) > 0) {
    out.append(b, n);
    if (out.size() > maxBytes) { fclose(f); return false; }
  }
  fclose(f);
  return true;
}

bool writeFileAtomic(const std::string& path, const std::string& data) {
  const std::string tmp = path + ".yeni";
  FILE* f = fopen(tmp.c_str(), "wb");
  if (!f) return false;
  bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
  ok = fflush(f) == 0 && ok;
  ok = fsync(fileno(f)) == 0 && ok;
  ok = fclose(f) == 0 && ok;
  if (!ok) { remove(tmp.c_str()); return false; }
#ifdef _WIN32
  remove(path.c_str());
#endif
  return rename(tmp.c_str(), path.c_str()) == 0;
}

App::App(Board& b, Sys& s, const std::string& dir) : b_(b), sys_(s), dir_(dir), en_(b, *this) {}

void App::begin(size_t ring) {
  ring_.resize(ring);
  struct stat st;
  const std::string rd = dir_ + "/r";
  if (stat(rd.c_str(), &st) != 0) MKDIR(rd.c_str());
  fsOk_ = stat(rd.c_str(), &st) == 0;
  freeKb_ = uint32_t(sys_.freeBytes() / 1024);
  if (!fsOk_) log(LogK::Err, "Kayıt alanı açılamadı");
  loadSettings();
  scanRuns();
}

// ───────── Ayarlar ─────────

void App::loadSettings() {
  Settings s;
  std::string t, e;
  JVal j;
  bool bad = false;
  if (readFile(dir_ + "/ayar.json", t, 64000)) bad |= !JParser::parse(t, j) || !readConfig(j, s.cfg, e);
  JVal k;
  if (readFile(dir_ + "/paket.json", t, 64000)) bad |= !JParser::parse(t, k) || !readProfiles(k, s.profiles, s.active, e);
  tx_ = s.cfg.net.tx;
  en_.begin(s);
  if (bad) log(LogK::Err, "Kayıtlı ayar okunamadı, varsayılan değerler kullanılıyor. Ayarları kontrol et");
}

bool App::saveSettings(const Settings& s) {
  JOut a, p;
  writeConfig(a, s.cfg, true);
  p.obj().key("profiles");
  writeProfiles(p, s.profiles);
  p.key("active").str(s.active).endObj();
  return writeFileAtomic(dir_ + "/ayar.json", a.s) && writeFileAtomic(dir_ + "/paket.json", p.s);
}

Settings App::settings() {
  std::lock_guard<std::mutex> l(em_);
  return en_.settings();
}

Resp App::putConfig(const JVal& j) {
  Settings s = settings();
  const auto old = s.cfg.net;
  std::string e;
  if (!readConfig(j, s.cfg, e)) return err(400, e);
  if (!saveSettings(s)) return err(500, "Ayar karta yazılamadı");
  {
    std::lock_guard<std::mutex> l(em_);
    en_.setSettings(s);
  }
  {
    std::lock_guard<std::mutex> l(tm_);
    tx_ = s.cfg.net.tx;
  }
  const auto& n = s.cfg.net;
  if (n.mode != old.mode || n.ssid != old.ssid || n.pass != old.pass || n.ap != old.ap || n.apPass != old.apPass || n.host != old.host) sys_.netChanged();
  changed();
  return okJson();
}

Resp App::putProfiles(const JVal& j) {
  Settings s = settings();
  std::string e;
  if (!readProfiles(j, s.profiles, s.active, e)) return err(400, e);
  if (!saveSettings(s)) return err(500, "Paketler karta yazılamadı");
  {
    std::lock_guard<std::mutex> l(em_);
    en_.setSettings(s);
  }
  changed();
  return okJson();
}

void App::resetNet() {
  Settings s = settings();
  s.cfg.net = Config().net;
  saveSettings(s);
  {
    std::lock_guard<std::mutex> l(em_);
    en_.setSettings(s);
  }
  log(LogK::Warn, "Ağ ayarı fabrika değerine döndü");
  sys_.netChanged();
  changed();
}

// ───────── İstekler ─────────

Resp App::handle(const std::string& m, const std::string& path, const std::string& body) {
  if (path == "/api/state" && m == "GET") return getState();
  if (path == "/api/runs" && m == "GET") return listRuns();
  if (path.compare(0, 10, "/api/runs/") == 0 && (m == "GET" || m == "DELETE")) return runFile(path.substr(10), m == "DELETE");
  if (path == "/api/regs" && m == "GET") {
    std::lock_guard<std::mutex> l(em_);
    std::string s = en_.regsJson();
    return s.empty() ? err(503, "BQ25798 yanıt vermiyor. Batarya veya güç girişi bağlı olmalı") : json(std::move(s));
  }
  if (path.compare(0, 9, "/api/cal/") == 0 && m == "GET") {
    for (int k = 0; k < CalCount; k++) {
      if (path.substr(9) != kCalKeys[k]) continue;
      float raw, sd;
      int n;
      std::lock_guard<std::mutex> l(em_);
      if (!en_.calRead(CalId(k), raw, sd, n)) return err(409, "Ölçüm hazır değil. Birkaç saniye sonra yeniden dene");
      JOut o;
      o.obj().key("raw").num(raw, 5).key("sd").num(sd, 5).key("n").num(n, 0).endObj();
      return json(std::move(o.s));
    }
    return err(404, "Bilinmeyen kanal");
  }
  if (m == "PUT" || m == "POST") {
    JVal j;
    if (!JParser::parse(body, j) || j.type != JVal::Obj) return err(400, "İstek okunamadı");
    if (path == "/api/config" && m == "PUT") return putConfig(j);
    if (path == "/api/profiles" && m == "PUT") return putProfiles(j);
    if (path == "/api/cmd" && m == "POST") return cmd(j);
  }
  return err(404, "Bilinmeyen istek");
}

Resp App::cmd(const JVal& j) {
  const JVal* c = j.get("cmd");
  if (!c || c->type != JVal::Str) return err(400, "Komut yok");
  const std::string& k = c->s;
  auto done = [](const std::string& e) { return e.empty() ? okJson() : err(409, e); };

  // stop her durumda kabul edilir. Yanıt, çıkışlar kapandıktan sonra döner.
  if (k == "stop") {
    std::lock_guard<std::mutex> l(em_);
    en_.stop();
    return okJson();
  }
  if (k == "start") {
    const JVal* g = j.get("prog");
    Program p;
    std::string e;
    if (!g || !readProgram(*g, p, e)) return err(400, e.empty() ? "Program yok" : e);
    std::lock_guard<std::mutex> l(em_);
    return done(en_.start(p));
  }
  if (k == "pause" || k == "resume" || k == "skip" || k == "ack") {
    std::string e;
    {
      std::lock_guard<std::mutex> l(em_);
      if (k == "pause") e = en_.pause();
      else if (k == "resume") e = en_.resume();
      else if (k == "skip") e = en_.skip();
      else en_.ack();
    }
    if (e.empty()) changed();
    return done(e);
  }
  if (k == "time") {
    const JVal* t = j.get("t");
    if (!t || t->type != JVal::Num || t->n < 1.7e12 || t->n > 4.1e12) return err(400, "Saat okunamadı");
    std::lock_guard<std::mutex> l(em_);
    // Test sırasında saat değişirse kayıttaki zaman ekseni kırılır.
    if (en_.active() && sys_.epochSet()) return err(409, "Test sürerken saat değiştirilmez");
    const uint64_t before = sys_.epochMs();
    const bool first = !sys_.epochSet();
    sys_.setEpoch(uint64_t(t->n));
    // Saat ayarlanmadan önceki olaylar 1970'ten başlar; onları da doğru zamana taşı.
    std::lock_guard<std::mutex> q(tm_);
    for (auto& e : ev_)
      if (e.t < 1600000000000ull) e.t += uint64_t(t->n) - before;
    if (first) gen_++;  // Açık sayfalar düzeltilen olayları yeniden okusun
    return okJson();
  }
  if (k == "restart") {
    {
      std::lock_guard<std::mutex> l(em_);
      en_.stop("Yeniden başlatma isteğiyle test durduruldu");
    }
    sys_.restart();
    return okJson();
  }
  if (k == "factory") {
    if (testActive()) return err(409, "Önce testi durdur");
    Settings s;
    if (!saveSettings(s)) return err(500, "Ayar karta yazılamadı");
    {
      std::lock_guard<std::mutex> l(em_);
      en_.setSettings(s);
    }
    log(LogK::Warn, "Fabrika ayarları yüklendi");
    sys_.netChanged();
    changed();
    return okJson();
  }
  return err(400, "Bilinmeyen komut");
}

Resp App::getState() {
  JOut o;
  o.s.reserve(6000);
  o.obj();
  {
    std::lock_guard<std::mutex> l(em_);
    const Settings& s = en_.settings();
    o.key("cfg");
    writeConfig(o, s.cfg, false);
    o.key("profiles");
    writeProfiles(o, s.profiles);
    o.key("active").str(s.active).key("run");
    if (en_.hasRun()) {
      const RunInfo& r = en_.run();
      o.obj().key("id").num(r.id, 0).key("t0").num(double(r.t0), 0).key("prog");
      writeProgram(o, r.prog);
      o.key("prof");
      writeProfile(o, r.prof);
      // Test, başladığı andaki sınırlarla çalışır; arayüz sonradan değişen ayarı değil bunları gösterir.
      o.key("lim").obj().key("tmin").num(r.cfg.prot.tmin, 1).key("tdie").num(r.cfg.prot.tdie, 0).key("hours").num(r.cfg.prot.hours, 1).key("imax").num(r.cfg.dis.imax, 2).endObj();
      o.key("step").num(r.step, 0).key("loop").num(r.loop, 0).endObj();
    } else {
      o.null();
    }
    o.key("t").raw(teleJson(en_.last()));
  }
  o.key("events").arr();
  {
    std::lock_guard<std::mutex> l(tm_);
    for (auto e = ev_.rbegin(); e != ev_.rend(); ++e) o.obj().key("t").num(double(e->t), 0).key("k").str(logKey(e->k)).key("m").str(e->m).endObj();
  }
  o.endArr();
  o.key("dev").obj().key("fw").str(kFwVersion);
  sys_.devInfo(o);
  o.key("free").num(double(freeKb_) * 1024, 0).endObj().endObj();
  return json(std::move(o.s));
}

// ───────── Yayın ─────────

void App::sample(const Tele& t, bool record) {
  {
    std::lock_guard<std::mutex> l(tm_);
    if (!ring_.empty()) {
      ring_[t.n % ring_.size()] = t;
      newest_ = t.n;
      if (count_ < ring_.size()) count_++;
      // Ölçümler gönderim aralığı kadar biriktirilip topluca yollanır, numara atlamaz.
      if (++txN_ >= tx_) { txN_ = 0; pub_ = t.n; }
    }
  }
  if (record) {
    std::lock_guard<std::mutex> l(qm_);
    if (jobs_.size() < 600) jobs_.push_back({Job::Row, RunMeta(), teleCsv(t)});
  }
}

void App::log(LogK k, const std::string& m) {
  std::lock_guard<std::mutex> l(tm_);
  ev_.push_back({++evSeq_, sys_.epochMs(), k, m});
  if (ev_.size() > 60) ev_.pop_front();
}

void App::changed() {
  std::lock_guard<std::mutex> l(tm_);
  gen_++;
}

SseCur App::sseOpen(uint32_t lastId) {
  std::lock_guard<std::mutex> l(tm_);
  SseCur c;
  c.log = evSeq_;
  c.gen = gen_;
  c.next = newest_;
  if (lastId && lastId < newest_) {
    const uint32_t oldest = newest_ - count_ + 1;
    c.next = std::max(lastId + 1, oldest);
  } else if (lastId && lastId == newest_) {
    c.next = newest_ + 1;
  }
  if (lastId) c.gen--;  // Yeniden bağlanan sayfa kopukken değişen durumu da okusun
  return c;
}

std::string App::sse(SseCur& c, size_t maxBytes) {
  std::string s;
  std::lock_guard<std::mutex> l(tm_);
  if (c.gen != gen_) {
    c.gen = gen_;
    s += "event: state\ndata: {}\n\n";
  }
  for (auto& e : ev_) {
    if (e.seq <= c.log) continue;
    JOut o;
    o.obj().key("t").num(double(e.t), 0).key("k").str(logKey(e.k)).key("m").str(e.m).endObj();
    s += "event: log\ndata: " + o.s + "\n\n";
    c.log = e.seq;
  }
  if (count_) {
    const uint32_t oldest = newest_ - count_ + 1;
    if (c.next < oldest) c.next = oldest;
    while (c.next <= pub_ && s.size() < maxBytes) {
      s += "event: t\nid: " + std::to_string(c.next) + "\ndata: " + teleJson(ring_[c.next % ring_.size()]) + "\n\n";
      c.next++;
    }
  }
  return s;
}

// ───────── Kayıt dosyaları ─────────

std::string App::runPath(uint32_t id, const char* ext) const { return dir_ + "/r/" + std::to_string(id) + ext; }

bool App::canRecord(std::string& why) {
  if (!fsOk_) { why = "Kayıt alanı açılamadı, test başlatılmadı"; return false; }
  if (freeKb_ < kMinFreeKb) { why = "Kayıt alanı dolu. Kayıtlar sayfasından eski kayıtları indirip sil"; return false; }
  return true;
}

void App::runStart(const RunMeta& m) {
  std::lock_guard<std::mutex> l(qm_);
  jobs_.push_back({Job::Start, m, ""});
}
void App::runEnd(const RunMeta& m) {
  std::lock_guard<std::mutex> l(qm_);
  jobs_.push_back({Job::End, m, ""});
}

void App::metaJson(JOut& o, const RunMeta& m) {
  // Arayüz kimliği metin olarak karşılaştırır.
  o.obj().key("id").str(std::to_string(m.id)).key("t0").num(double(m.t0), 0).key("name").str(m.name).key("prof").str(m.prof).key("cells").num(m.cells, 0).key("cap").num(m.cap, 0);
  o.key("wifi").boolean(m.wifi).key("mah").num(m.mah, 1).key("wh").num(m.wh, 3).key("i").num(m.i, 3).key("dur").num(m.dur, 0).key("end").str(m.end).endObj();
}

bool App::readMeta(const std::string& txt, RunMeta& m) {
  JVal j;
  if (!JParser::parse(txt, j) || j.type != JVal::Obj) return false;
  auto num = [&](const char* k, double d) { const JVal* x = j.get(k); return x && x->type == JVal::Num ? x->n : d; };
  auto str = [&](const char* k) { const JVal* x = j.get(k); return x && x->type == JVal::Str ? x->s : std::string(); };
  m.id = uint32_t(strtoul(str("id").c_str(), nullptr, 10));
  m.t0 = uint64_t(num("t0", 0));
  m.name = str("name");
  m.prof = str("prof");
  m.cells = int(num("cells", 1));
  m.cap = float(num("cap", 0));
  m.mah = float(num("mah", NAN));
  m.wh = float(num("wh", NAN));
  m.i = float(num("i", NAN));
  m.dur = float(num("dur", 0));
  m.end = str("end");
  const JVal* w = j.get("wifi");
  m.wifi = !w || w->b;
  return m.id != 0;
}

bool App::writeMeta(const RunMeta& m) {
  JOut o;
  metaJson(o, m);
  return writeFileAtomic(runPath(m.id, ".json"), o.s);
}

void App::scanRuns() {
  if (!fsOk_) return;
  std::lock_guard<std::mutex> l(fm_);
  std::vector<std::string> names;
  if (DIR* d = opendir((dir_ + "/r").c_str())) {
    while (dirent* e = readdir(d)) {
      std::string n = e->d_name;
      if (n.size() > 5 && n.compare(n.size() - 5, 5, ".json") == 0) names.push_back(n);
    }
    closedir(d);
  }
  for (auto& n : names) {
    std::string t;
    RunMeta m;
    if (!readFile(dir_ + "/r/" + n, t, 4000) || !readMeta(t, m)) continue;
    if (m.end == "run") {
      // Kart bu test sürerken kapanmış. Sonuç, kayıttaki son satırdan alınır; test sürdürülmez.
      m.end = "fault";
      if (FILE* f = fopen(runPath(m.id, ".csv").c_str(), "rb")) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, std::max(0L, sz - 1024), SEEK_SET);
        char b[1025];
        size_t k = fread(b, 1, 1024, f);
        fclose(f);
        std::string tail(b, k);
        size_t e = tail.rfind('\n');
        size_t s = e == std::string::npos || e == 0 ? std::string::npos : tail.rfind('\n', e - 1);
        if (s != std::string::npos) {
          std::vector<std::string> c(1);
          for (char ch : tail.substr(s + 1, e - s - 1)) { if (ch == ',') c.emplace_back(); else c.back() += ch; }
          if (c.size() == 15 && isdigit((unsigned char)c[1][0])) {
            m.dur = float((strtod(c[1].c_str(), nullptr) - double(m.t0)) / 1000);
            if (c[2] == "discharge") { m.mah = strtof(c[13].c_str(), nullptr); m.wh = strtof(c[14].c_str(), nullptr); m.i = std::fabs(strtof(c[6].c_str(), nullptr)); }
          }
        }
      }
      writeMeta(m);
      log(LogK::Warn, m.name + " enerji kesildiği için yarıda kaldı. Kaydı korundu, test sürdürülmedi");
    }
    runs_.push_back(m);
    nextId_ = std::max(nextId_, m.id + 1);
  }
  std::sort(runs_.begin(), runs_.end(), [](const RunMeta& a, const RunMeta& b) { return a.id < b.id; });
}

void App::closeFile() {
  if (!f_) return;
  fflush(f_);
  fsync(fileno(f_));
  fclose(f_);
  f_ = nullptr;
}

void App::recorder(uint64_t now) {
  for (;;) {
    Job j;
    {
      std::lock_guard<std::mutex> l(qm_);
      if (jobs_.empty()) break;
      j = std::move(jobs_.front());
      jobs_.pop_front();
    }
    std::lock_guard<std::mutex> l(fm_);
    if (j.k == Job::Start) {
      closeFile();
      fileId_ = j.m.id;
      if (writeMeta(j.m)) f_ = fopen(runPath(fileId_, ".csv").c_str(), "wb");
      if (f_) {
        setvbuf(f_, nullptr, _IOFBF, 2048);
        fputs(kCsvHead, f_);
      } else {
        log(LogK::Err, "Kayıt dosyası açılamadı. Test sürüyor, ölçümler karta yazılmıyor");
      }
      flushAt_ = now + 10000;
    } else if (j.k == Job::Row && f_) {
      if (fwrite(j.row.data(), 1, j.row.size(), f_) != j.row.size() || freeKb_ < kStopFreeKb) {
        closeFile();
        log(LogK::Err, "Kayıt alanı doldu. Test sürüyor, yeni ölçümler karta yazılmıyor");
      }
    } else if (j.k == Job::End) {
      closeFile();
      if (!writeMeta(j.m)) log(LogK::Err, "Kayıt özeti yazılamadı");
      runs_.push_back(j.m);
      freeAt_ = 0;
      changed();
    }
  }
  std::lock_guard<std::mutex> l(fm_);
  if (f_ && now >= flushAt_) {
    flushAt_ = now + 10000;  // Enerji kesilirse en çok son 10 s kaybolur
    if (fflush(f_) != 0 || fsync(fileno(f_)) != 0) {
      fclose(f_);
      f_ = nullptr;
      log(LogK::Err, "Kayıt yazılamadı. Test sürüyor, yeni ölçümler karta yazılmıyor");
    }
  }
  if (now >= freeAt_) {
    freeAt_ = now + 60000;
    freeKb_ = uint32_t(sys_.freeBytes() / 1024);
  }
}

Resp App::listRuns() {
  std::lock_guard<std::mutex> l(fm_);
  JOut o;
  o.s.reserve(220 * runs_.size() + 8);
  o.arr();
  size_t k = 0;
  for (auto r = runs_.rbegin(); r != runs_.rend() && k < kMaxRuns; ++r, ++k) metaJson(o, *r);
  o.endArr();
  return json(std::move(o.s));
}

Resp App::runFile(const std::string& name, bool del) {
  uint32_t id = 0;
  const bool live = name == "live.csv";
  if (live) {
    std::lock_guard<std::mutex> l(em_);
    id = en_.hasRun() ? en_.run().id : 0;
  } else {
    std::string d = name;
    if (!del) {
      if (d.size() < 5 || d.compare(d.size() - 4, 4, ".csv") != 0) return err(404, "Kayıt yok");
      d.resize(d.size() - 4);
    }
    if (d.empty() || d.size() > 9 || d.find_first_not_of("0123456789") != std::string::npos) return err(404, "Kayıt yok");
    id = uint32_t(strtoul(d.c_str(), nullptr, 10));
  }
  std::lock_guard<std::mutex> l(fm_);
  if (del) {
    if (f_ && fileId_ == id) return err(409, "Bu kayıt şu an yazılıyor");
    auto it = std::find_if(runs_.begin(), runs_.end(), [&](const RunMeta& r) { return r.id == id; });
    if (it == runs_.end()) return err(404, "Kayıt yok");
    struct stat st;
    if (stat(runPath(id, ".csv").c_str(), &st) == 0 && remove(runPath(id, ".csv").c_str()) != 0) return err(409, "Kayıt kullanımda, biraz sonra yeniden dene");
    remove(runPath(id, ".json").c_str());
    runs_.erase(it);
    freeAt_ = 0;
    return okJson();
  }
  if (f_ && fileId_ == id) { fflush(f_); fsync(fileno(f_)); }
  Resp r;
  r.type = "text/csv; charset=utf-8";
  struct stat st;
  if (!id || stat(runPath(id, ".csv").c_str(), &st) != 0) {
    if (!live) return err(404, "Kayıt yok");
    r.body = kCsvHead;
    return r;
  }
  r.file = runPath(id, ".csv");
  r.len = size_t(st.st_size);
  return r;
}

bool App::readChunk(const std::string& path, size_t off, std::string& out, size_t n) {
  std::lock_guard<std::mutex> l(fm_);
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return false;
  out.resize(n);
  const bool ok = fseek(f, long(off), SEEK_SET) == 0 && fread(&out[0], 1, n, f) == n;
  fclose(f);
  return ok;
}

// ───────── Diğer görevler için ─────────

void App::tick() {
  std::lock_guard<std::mutex> l(em_);
  en_.tick();
}
void App::localStop(const char* why) {
  std::lock_guard<std::mutex> l(em_);
  en_.stop(why);
}
void App::setLink(bool up) {
  std::lock_guard<std::mutex> l(em_);
  en_.setLink(up);
}
bool App::wifiWanted() {
  std::lock_guard<std::mutex> l(em_);
  return en_.wifiWanted();
}
bool App::testActive() {
  std::lock_guard<std::mutex> l(em_);
  return en_.active();
}
bool App::beginOta(std::string& why) {
  std::lock_guard<std::mutex> l(em_);
  if (en_.active()) { why = "Önce testi durdur"; return false; }
  en_.setBusy(true);
  return true;
}
void App::endOta() {
  std::lock_guard<std::mutex> l(em_);
  en_.setBusy(false);
}
std::string App::statusLine() {
  std::lock_guard<std::mutex> l(em_);
  const Tele& t = en_.last();
  char b[200];
  snprintf(b, sizeof b, "%s  Vbat=%.3f V  I=%.3f A  Vin=%.2f V  Vsys=%.2f V  NTC=%.1f C  BQ=%.1f C  pwm=%.0f%%  %.1f mAh  %s", stKey(t.st), t.vb, t.ib, t.vin, t.vs, t.tb, t.td, t.d * 100, t.mah, fltKey(t.flt));
  return b;
}

}  // namespace btc
