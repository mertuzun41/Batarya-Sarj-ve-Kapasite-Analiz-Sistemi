// Motoru, kayıt dosyalarını ve /api isteklerini birleştirir. Ağ katmanından bağımsızdır.
//
// Görevler: denetim görevi tick(), kayıt görevi recorder(), web görevi handle(), yayın görevi sse() çağırır.
// Kilit sırası: em_ (motor) alınmışken qm_/tm_ alınabilir, tersi yapılmaz.
#pragma once
#include <deque>
#include <mutex>

#include "engine.h"

namespace btc {

extern const char* const kFwVersion;

// Kartın ağ, saat ve sistem işleri
struct Sys {
  virtual ~Sys() {}
  virtual void restart() = 0;     // Yanıt gittikten sonra uygular
  virtual void netChanged() = 0;  // Ağ ayarı değişti
  virtual uint64_t epochMs() = 0;
  virtual bool epochSet() = 0;
  virtual void setEpoch(uint64_t ms) = 0;
  virtual void devInfo(JOut& o) = 0;  // "ip", "rssi", "up" alanlarını yazar
  virtual uint64_t freeBytes() = 0;
};

struct Resp {
  int code = 200;
  const char* type = "text/plain; charset=utf-8";
  std::string body;
  std::string file;  // Doluysa gövde bu dosyanın ilk len baytıdır
  size_t len = 0;
};

struct SseCur {
  uint32_t next = 0, log = 0, gen = 0;
};

class App : public Sink {
 public:
  App(Board& b, Sys& s, const std::string& dir);
  ~App() { closeFile(); }
  void begin(size_t ring);  // ring: tekrar gönderim için bellekte tutulan ölçüm sayısı

  void tick();
  void recorder(uint64_t nowMs);
  Resp handle(const std::string& method, const std::string& path, const std::string& body);

  // Resp.file gövdesinden parça okur. Kayıt görevi aynı dosyaya yazarken de tutarlıdır.
  bool readChunk(const std::string& path, size_t off, std::string& out, size_t n);

  // Yeni bağlanan akış. lastId: tarayıcının Last-Event-ID değeri, yoksa 0.
  SseCur sseOpen(uint32_t lastId);
  std::string sse(SseCur& c, size_t maxBytes);

  void localStop(const char* why);  // BOOT tuşu veya seri komut
  void resetNet();                  // Ağ ayarını fabrika değerine döndürür
  void setLink(bool up);
  bool beginOta(std::string& why);
  void endOta();
  void addLog(LogK k, const std::string& m) { log(k, m); }

  bool wifiWanted();
  bool testActive();
  Settings settings();
  std::string statusLine();  // Seri konsol için

  // Sink
  uint32_t nextRunId() override { return nextId_++; }
  bool canRecord(std::string& why) override;
  void sample(const Tele& t, bool record) override;
  void runStart(const RunMeta& m) override;
  void runEnd(const RunMeta& m) override;
  void log(LogK k, const std::string& m) override;
  void changed() override;

 private:
  struct Ev { uint32_t seq; uint64_t t; LogK k; std::string m; };
  struct Job { enum { Start, Row, End } k; RunMeta m; std::string row; };

  Board& b_;
  Sys& sys_;
  std::string dir_;
  std::mutex em_, qm_, tm_, fm_;  // motor, kayıt kuyruğu, yayın verisi, dosya ve kayıt listesi
  Engine en_;

  // tm_
  std::vector<Tele> ring_;
  uint32_t newest_ = 0, pub_ = 0, count_ = 0;
  int txN_ = 0, tx_ = 1;
  std::deque<Ev> ev_;
  uint32_t evSeq_ = 0, gen_ = 1;

  std::deque<Job> jobs_;  // qm_

  // fm_
  std::vector<RunMeta> runs_;  // eskiden yeniye
  FILE* f_ = nullptr;
  uint32_t fileId_ = 0;
  uint64_t flushAt_ = 0, freeAt_ = 0;
  volatile uint32_t freeKb_ = 0;
  volatile bool fsOk_ = false;
  uint32_t nextId_ = 1;

  std::string runPath(uint32_t id, const char* ext) const;
  void loadSettings();
  bool saveSettings(const Settings& s);
  void scanRuns();
  void closeFile();
  bool writeMeta(const RunMeta& m);
  static bool readMeta(const std::string& txt, RunMeta& m);
  static void metaJson(JOut& o, const RunMeta& m);
  Resp cmd(const JVal& j);
  Resp getState();
  Resp putConfig(const JVal& j);
  Resp putProfiles(const JVal& j);
  Resp listRuns();
  Resp runFile(const std::string& name, bool del);
};

bool readFile(const std::string& path, std::string& out, size_t maxBytes);
bool writeFileAtomic(const std::string& path, const std::string& data);

}  // namespace btc
