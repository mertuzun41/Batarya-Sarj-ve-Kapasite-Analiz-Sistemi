// Ayarlar, batarya paketi, test programı ve kartın değişmez sınırları.
// Alan adları ve varsayılanlar arayuz/index.html içindeki CFG0 ve PROF0 ile aynıdır.
#pragma once
#include <array>
#include <string>
#include <vector>

#include "json.h"

namespace btc {

// RevC donanımının sınırları. Tarayıcıdan ne gelirse gelsin bunlar aşılmaz.
namespace hw {
constexpr float kIchgMax = 3.0f;    // F3 sigortası
constexpr float kIdisMax = 2.5f;    // Q8, R34 ve F3 payı
constexpr float kIinMax = 3.0f;     // F1/F2 ve ILIM_HIZ bölücüsü
constexpr float kRsh = 0.1f;        // R34
constexpr float kVcellMax = 4.2f;
constexpr float kVcellMin = 2.5f;
constexpr float kNoBat = 2.7f;      // Batarya yokken BAT ucu yaklaşık 2,5 V'ta tutulur (SLUSDV2C 7.3.6)
constexpr float kFanMinSys = 14.0f;
inline float sysMin(int cells) { static const float v[4] = {3.5f, 7, 9, 12}; return v[cells - 1]; }
}  // namespace hw

struct Profile {
  std::string id = "p1", name = "Yeni paket", chem = "liion";
  int cells = 1;
  float cap = 2000, vcell = 4.2f, ichg = 1, iterm = 0.12f, ipre = 0.12f;
  int lowv = 3, vrech = 200;
  float vcut = 3, idis = 0.5f, tmax = 55;
  bool bms = false;
};

enum class Kind : uint8_t { Charge, Rest, Discharge };
const char* kindKey(Kind k);

struct Step {
  Kind k = Kind::Rest;
  float v = 4.2f, i = 0.5f, it = 0.12f;  // şarj: V/hücre, A, bitirme A. deşarj: i
  float m = 30;                          // dinlenme, dakika
  bool res = false;                      // deşarj: tam yük
  float vc = 3;                          // deşarj: kesme, V/hücre
};

enum class WifiMode : uint8_t { On, Off, Alt };

struct Program {
  std::string name = "Test";
  int loops = 1;
  WifiMode wifi = WifiMode::On;
  std::vector<Step> steps;
};

struct CalCh {
  float g = 1, o = 0;
  double date = 0;
  std::vector<std::array<float, 2>> pts, ver;
  float apply(float raw) const { return raw * g + o; }
};
enum CalId : uint8_t { CalVb, CalIl, CalIc, CalTb, CalCount };
extern const char* const kCalKeys[CalCount];

struct Config {
  struct { std::string src = "auto"; bool vindpmMan = false; float vindpmV = 12, iin = 2; int ovp = 0; } in;
  struct { int tmr = 2, pre = 0, top = 0; bool tmr2x = true; int wd = 5, treg = 2, tshut = 1; } chg;
  struct { int cool = 1, coolI = 1, warm = 1, warmV = 3, warmI = 2; } jeita;
  struct { float r = 8.2f, pmax = 25, imax = 2, pwm = 5, ramp = 2, kp = 0.4f, ki = 2; } dis;
  struct { float tmin = 0, tdie = 100, hours = 24; bool linkStop = false; float linkMin = 5; } prot;
  struct { std::string mode = "auto"; float on = 45, off = 38, p = 8, after = 60; } fan;
  struct { int per = 1; bool cal = true; } log;
  struct { std::string mode = "ap", ssid, pass, ap = "Batarya-Test", apPass = "batarya1234", host = "batarya"; int tx = 1; } net;
  struct { std::string name = "Batarya test cihazı"; } dev;
  std::array<CalCh, CalCount> cal;
};

struct Settings {
  Config cfg;
  std::vector<Profile> profiles{Profile()};
  std::string active = "p1";
  const Profile& prof() const {
    for (auto& p : profiles)
      if (p.id == active) return p;
    return profiles.front();
  }
};

// JSON'dan okur. Eksik alan eski değerinde kalır, sınır dışı sayı sınıra çekilir.
// Güvenle düzeltilemeyen bir değer varsa false döner ve err doldurulur; out değişmez.
bool readConfig(const JVal& j, Config& out, std::string& err);
bool readProfiles(const JVal& j, std::vector<Profile>& out, std::string& active, std::string& err);
bool readProgram(const JVal& j, Program& out, std::string& err);

// withPass=false: parolalar boş yazılır.
void writeConfig(JOut& o, const Config& c, bool withPass);
void writeProfile(JOut& o, const Profile& p);
void writeProfiles(JOut& o, const std::vector<Profile>& ps);
void writeProgram(JOut& o, const Program& p);

// Metni UTF-8 karakter bölmeden kısaltır, denetim karakterlerini atar.
std::string clip(const std::string& s, size_t bytes);

// Yük direnciyle bu gerilimde erişilebilen en yüksek akım.
inline float loadMax(const Config& c, float v) { return v / (c.dis.r + hw::kRsh); }

}  // namespace btc
