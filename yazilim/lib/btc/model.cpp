#include "model.h"

#include <algorithm>

namespace btc {

const char* const kCalKeys[CalCount] = {"vb", "il", "ic", "tb"};

const char* kindKey(Kind k) { return k == Kind::Charge ? "charge" : k == Kind::Rest ? "rest" : "discharge"; }

std::string clip(const std::string& s, size_t bytes) {
  std::string o;
  for (unsigned char c : s)
    if (c >= 0x20 && c != 0x7F) o += char(c);
  if (o.size() > bytes) {
    size_t n = bytes;
    while (n > 0 && ((unsigned char)o[n] & 0xC0) == 0x80) n--;
    o.resize(n);
  }
  return o;
}

namespace {

void num(const JVal* j, const char* k, float& v, float lo, float hi) {
  const JVal* x = j ? j->get(k) : nullptr;
  if (x && x->type == JVal::Num) v = float(std::min<double>(hi, std::max<double>(lo, x->n)));
}
void integer(const JVal* j, const char* k, int& v, int lo, int hi) {
  const JVal* x = j ? j->get(k) : nullptr;
  if (x && x->type == JVal::Num) v = int(std::lround(std::min<double>(hi, std::max<double>(lo, x->n))));
}
void boolean(const JVal* j, const char* k, bool& v) {
  const JVal* x = j ? j->get(k) : nullptr;
  if (x && x->type == JVal::Bool) v = x->b;
}
void text(const JVal* j, const char* k, std::string& v, size_t bytes) {
  const JVal* x = j ? j->get(k) : nullptr;
  if (x && x->type == JVal::Str) v = clip(x->s, bytes);
}
void choice(const JVal* j, const char* k, std::string& v, std::initializer_list<const char*> opts) {
  const JVal* x = j ? j->get(k) : nullptr;
  if (!x || x->type != JVal::Str) return;
  for (auto o : opts)
    if (x->s == o) v = x->s;
}

bool idOk(const std::string& s) {
  if (s.empty() || s.size() > 24) return false;
  for (char c : s)
    if (!isalnum((unsigned char)c) && c != '-' && c != '_') return false;
  return true;
}

bool readPoints(const JVal* j, std::vector<std::array<float, 2>>& out) {
  if (!j) return true;
  if (j->type != JVal::Arr || j->a.size() > 24) return false;
  std::vector<std::array<float, 2>> v;
  for (auto& p : j->a) {
    if (p.type != JVal::Arr || p.a.size() != 2 || p.a[0].type != JVal::Num || p.a[1].type != JVal::Num) return false;
    if (std::fabs(p.a[0].n) > 1000 || std::fabs(p.a[1].n) > 1000) return false;
    v.push_back({float(p.a[0].n), float(p.a[1].n)});
  }
  out = v;
  return true;
}

void writePoints(JOut& o, const char* k, const std::vector<std::array<float, 2>>& v) {
  o.key(k).arr();
  for (auto& p : v) o.arr().num(p[0], 5).num(p[1], 5).endArr();
  o.endArr();
}

}  // namespace

bool readConfig(const JVal& j, Config& out, std::string& err) {
  if (j.type != JVal::Obj) { err = "Ayar biçimi hatalı"; return false; }
  Config c = out;
  const JVal* s = j.get("in");
  choice(s, "src", c.in.src, {"auto", "j1", "j2"});
  std::string vd = c.in.vindpmMan ? "man" : "auto";
  choice(s, "vindpm", vd, {"auto", "man"});
  c.in.vindpmMan = vd == "man";
  num(s, "vindpmV", c.in.vindpmV, 3.6f, 22);
  num(s, "iin", c.in.iin, 0.1f, hw::kIinMax);
  integer(s, "ovp", c.in.ovp, 0, 3);

  s = j.get("chg");
  integer(s, "tmr", c.chg.tmr, 0, 3);
  integer(s, "pre", c.chg.pre, 0, 1);
  integer(s, "top", c.chg.top, 0, 3);
  boolean(s, "tmr2x", c.chg.tmr2x);
  integer(s, "wd", c.chg.wd, 3, 7);  // Gözetim kapatılamaz
  integer(s, "treg", c.chg.treg, 0, 3);
  integer(s, "tshut", c.chg.tshut, 0, 3);

  s = j.get("jeita");
  integer(s, "cool", c.jeita.cool, 0, 3);
  integer(s, "coolI", c.jeita.coolI, 0, 3);
  integer(s, "warm", c.jeita.warm, 0, 3);
  integer(s, "warmV", c.jeita.warmV, 0, 7);
  integer(s, "warmI", c.jeita.warmI, 0, 3);

  s = j.get("dis");
  num(s, "r", c.dis.r, 1, 200);
  num(s, "pmax", c.dis.pmax, 1, 45);
  num(s, "imax", c.dis.imax, 0.1f, hw::kIdisMax);
  num(s, "pwm", c.dis.pwm, 1, 20);
  num(s, "ramp", c.dis.ramp, 0, 30);
  num(s, "kp", c.dis.kp, 0, 0.8f);  // 10 ms örneklemede kararlılık sınırı 1'dir
  num(s, "ki", c.dis.ki, 0.1f, 20);

  s = j.get("prot");
  num(s, "tmin", c.prot.tmin, -10, 15);
  num(s, "tdie", c.prot.tdie, 60, 120);
  num(s, "hours", c.prot.hours, 1, 72);
  std::string ln = c.prot.linkStop ? "stop" : "go";
  choice(s, "link", ln, {"go", "stop"});
  c.prot.linkStop = ln == "stop";
  num(s, "linkMin", c.prot.linkMin, 1, 120);

  s = j.get("fan");
  choice(s, "mode", c.fan.mode, {"auto", "on", "off"});
  num(s, "on", c.fan.on, 30, 80);
  num(s, "off", c.fan.off, 25, 75);
  if (c.fan.off > c.fan.on - 1) c.fan.off = c.fan.on - 1;
  num(s, "p", c.fan.p, 1, 45);
  num(s, "after", c.fan.after, 0, 600);

  s = j.get("log");
  integer(s, "per", c.log.per, 1, 30);
  boolean(s, "cal", c.log.cal);

  s = j.get("net");
  choice(s, "mode", c.net.mode, {"ap", "sta", "fallback"});
  text(s, "ssid", c.net.ssid, 32);
  text(s, "ap", c.net.ap, 32);
  text(s, "host", c.net.host, 24);
  integer(s, "tx", c.net.tx, 1, 5);
  std::string pw;
  text(s, "pass", pw, 63);
  if (!pw.empty()) c.net.pass = pw;
  pw.clear();
  text(s, "apPass", pw, 63);
  if (!pw.empty()) {
    if (pw.size() < 8) { err = "Kartın ağ parolası en az 8 karakter olmalı"; return false; }
    c.net.apPass = pw;
  }
  if (c.net.ap.empty()) { err = "Kartın ağ adı boş olamaz"; return false; }
  if (c.net.mode != "ap" && c.net.ssid.empty()) { err = "Katılacağı ağın adı boş"; return false; }
  for (auto& ch : c.net.host) {
    ch = char(tolower((unsigned char)ch));
    if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-')) { err = "Adres yalnız İngilizce harf, rakam ve tire içerebilir"; return false; }
  }
  if (c.net.host.empty() || c.net.host.front() == '-' || c.net.host.back() == '-') { err = "Adres boş olamaz, tireyle başlayıp bitemez"; return false; }

  text(j.get("dev"), "name", c.dev.name, 120);
  if (c.dev.name.empty()) c.dev.name = "Batarya test cihazı";

  // Kalibrasyon korumaları da etkiler: ölçümü çok saptıran bir düzeltme sınıra çekilmez, reddedilir.
  static const struct { float g0, g1, o; const char* name; } lim[CalCount] = {
      {0.95f, 1.05f, 0.3f, "Batarya gerilimi"}, {0.7f, 1.3f, 0.25f, "Yük akımı"}, {0.8f, 1.2f, 0.25f, "Şarj akımı"}, {0.8f, 1.2f, 10, "Batarya sıcaklığı"}};
  if (const JVal* ca = j.get("cal")) {
    for (int k = 0; k < CalCount; k++) {
      const JVal* x = ca->get(kCalKeys[k]);
      if (!x) continue;
      CalCh& q = c.cal[k];
      const JVal *g = x->get("g"), *o = x->get("o"), *d = x->get("date");
      if (g && g->type == JVal::Num) q.g = float(g->n);
      if (o && o->type == JVal::Num) q.o = float(o->n);
      if (d && d->type == JVal::Num) q.date = d->n;
      if (!(q.g >= lim[k].g0 && q.g <= lim[k].g1 && std::fabs(q.o) <= lim[k].o)) {
        err = std::string(lim[k].name) + " kalibrasyonu ölçümü çok değiştiriyor. Noktaları ve referans değerlerini kontrol et";
        return false;
      }
      if (!readPoints(x->get("pts"), q.pts) || !readPoints(x->get("ver"), q.ver)) { err = "Kalibrasyon noktaları okunamadı"; return false; }
    }
  }
  out = c;
  return true;
}

bool readProfiles(const JVal& j, std::vector<Profile>& out, std::string& active, std::string& err) {
  const JVal* a = j.get("profiles");
  if (!a || a->type != JVal::Arr || a->a.empty()) { err = "En az bir paket gerekli"; return false; }
  if (a->a.size() > 24) { err = "En çok 24 paket kaydedilebilir"; return false; }
  std::vector<Profile> v;
  for (auto& x : a->a) {
    Profile p;
    p.id.clear();
    text(&x, "id", p.id, 24);
    if (!idOk(p.id)) { err = "Paket kimliği hatalı"; return false; }
    for (auto& q : v)
      if (q.id == p.id) { err = "Aynı kimlikte iki paket var"; return false; }
    text(&x, "name", p.name, 120);
    if (p.name.empty()) p.name = "Paket";
    choice(&x, "chem", p.chem, {"liion", "lipo"});
    const JVal* n = x.get("cells");
    // Hücre sayısı sınıra çekilmez: yanlışsa bütün gerilimler yanlış olur.
    if (!n || n->type != JVal::Num || (n->n != 1 && n->n != 2 && n->n != 3 && n->n != 4)) { err = "Hücre sayısı 1 ile 4 arasında tam sayı olmalı"; return false; }
    p.cells = int(n->n);
    num(&x, "cap", p.cap, 50, 50000);
    num(&x, "vcell", p.vcell, 3.7f, hw::kVcellMax);
    num(&x, "ichg", p.ichg, 0.05f, hw::kIchgMax);
    num(&x, "iterm", p.iterm, 0.04f, 1);
    num(&x, "ipre", p.ipre, 0.04f, 2);
    integer(&x, "lowv", p.lowv, 0, 3);
    integer(&x, "vrech", p.vrech, 50, 800);
    p.vrech = (p.vrech + 25) / 50 * 50;
    num(&x, "vcut", p.vcut, hw::kVcellMin, 3.6f);
    num(&x, "idis", p.idis, 0.05f, hw::kIdisMax);
    num(&x, "tmax", p.tmax, 35, 60);
    boolean(&x, "bms", p.bms);
    v.push_back(p);
  }
  std::string act;
  text(&j, "active", act, 24);
  bool found = false;
  for (auto& p : v) found |= p.id == act;
  out = v;
  active = found ? act : v.front().id;
  return true;
}

bool readProgram(const JVal& j, Program& out, std::string& err) {
  Program p;
  text(&j, "name", p.name, 120);
  if (p.name.empty()) p.name = "Test";
  integer(&j, "loops", p.loops, 1, 20);
  std::string w = "on";
  choice(&j, "wifi", w, {"on", "off", "alt"});
  p.wifi = w == "off" ? WifiMode::Off : w == "alt" ? WifiMode::Alt : WifiMode::On;
  const JVal* a = j.get("steps");
  if (!a || a->type != JVal::Arr || a->a.empty() || a->a.size() > 20) { err = "Program 1 ile 20 arasında adım içermeli"; return false; }
  for (auto& x : a->a) {
    Step s;
    std::string k, mode = "cc";
    choice(&x, "k", k, {"charge", "rest", "discharge"});
    if (k.empty()) { err = "Bilinmeyen program adımı"; return false; }
    s.k = k == "charge" ? Kind::Charge : k == "rest" ? Kind::Rest : Kind::Discharge;
    if (s.k == Kind::Charge) {
      num(&x, "v", s.v, 3.7f, hw::kVcellMax);
      num(&x, "i", s.i, 0.05f, hw::kIchgMax);
      num(&x, "it", s.it, 0.04f, 1);
    } else if (s.k == Kind::Rest) {
      num(&x, "m", s.m, 1, 1440);
    } else {
      choice(&x, "mode", mode, {"cc", "res"});
      s.res = mode == "res";
      num(&x, "i", s.i, 0.05f, hw::kIdisMax);
      num(&x, "vc", s.vc, hw::kVcellMin, 4);
    }
    p.steps.push_back(s);
  }
  out = p;
  return true;
}

void writeConfig(JOut& o, const Config& c, bool withPass) {
  o.obj();
  o.key("in").obj().key("src").str(c.in.src).key("vindpm").str(c.in.vindpmMan ? "man" : "auto").key("vindpmV").num(c.in.vindpmV, 2).key("iin").num(c.in.iin, 3).key("ovp").num(c.in.ovp, 0).endObj();
  o.key("chg").obj().key("tmr").num(c.chg.tmr, 0).key("pre").num(c.chg.pre, 0).key("top").num(c.chg.top, 0).key("tmr2x").boolean(c.chg.tmr2x).key("wd").num(c.chg.wd, 0).key("treg").num(c.chg.treg, 0).key("tshut").num(c.chg.tshut, 0).endObj();
  o.key("jeita").obj().key("cool").num(c.jeita.cool, 0).key("coolI").num(c.jeita.coolI, 0).key("warm").num(c.jeita.warm, 0).key("warmV").num(c.jeita.warmV, 0).key("warmI").num(c.jeita.warmI, 0).endObj();
  o.key("dis").obj().key("r").num(c.dis.r, 3).key("pmax").num(c.dis.pmax, 2).key("imax").num(c.dis.imax, 3).key("pwm").num(c.dis.pwm, 2).key("ramp").num(c.dis.ramp, 2).key("kp").num(c.dis.kp, 3).key("ki").num(c.dis.ki, 3).endObj();
  o.key("prot").obj().key("tmin").num(c.prot.tmin, 1).key("tdie").num(c.prot.tdie, 1).key("hours").num(c.prot.hours, 2).key("link").str(c.prot.linkStop ? "stop" : "go").key("linkMin").num(c.prot.linkMin, 1).endObj();
  o.key("fan").obj().key("mode").str(c.fan.mode).key("on").num(c.fan.on, 1).key("off").num(c.fan.off, 1).key("p").num(c.fan.p, 1).key("after").num(c.fan.after, 0).endObj();
  o.key("log").obj().key("per").num(c.log.per, 0).key("cal").boolean(c.log.cal).endObj();
  o.key("net").obj().key("mode").str(c.net.mode).key("ssid").str(c.net.ssid).key("pass").str(withPass ? c.net.pass : "").key("ap").str(c.net.ap).key("apPass").str(withPass ? c.net.apPass : "").key("host").str(c.net.host).key("tx").num(c.net.tx, 0).endObj();
  o.key("dev").obj().key("name").str(c.dev.name).endObj();
  o.key("cal").obj();
  for (int k = 0; k < CalCount; k++) {
    auto& q = c.cal[k];
    o.key(kCalKeys[k]).obj().key("g").num(q.g, 6).key("o").num(q.o, 6).key("date").num(q.date, 0);
    writePoints(o, "pts", q.pts);
    writePoints(o, "ver", q.ver);
    o.endObj();
  }
  o.endObj().endObj();
}

void writeProfile(JOut& o, const Profile& p) {
  o.obj().key("id").str(p.id).key("name").str(p.name).key("chem").str(p.chem).key("cells").num(p.cells, 0).key("cap").num(p.cap, 0);
  o.key("vcell").num(p.vcell, 3).key("ichg").num(p.ichg, 3).key("iterm").num(p.iterm, 3).key("ipre").num(p.ipre, 3).key("lowv").num(p.lowv, 0).key("vrech").num(p.vrech, 0);
  o.key("vcut").num(p.vcut, 3).key("idis").num(p.idis, 3).key("tmax").num(p.tmax, 1).key("bms").boolean(p.bms).endObj();
}

void writeProfiles(JOut& o, const std::vector<Profile>& ps) {
  o.arr();
  for (auto& p : ps) writeProfile(o, p);
  o.endArr();
}

void writeProgram(JOut& o, const Program& p) {
  o.obj().key("name").str(p.name).key("loops").num(p.loops, 0).key("wifi").str(p.wifi == WifiMode::On ? "on" : p.wifi == WifiMode::Off ? "off" : "alt").key("steps").arr();
  for (auto& s : p.steps) {
    o.obj().key("k").str(kindKey(s.k));
    if (s.k == Kind::Charge) o.key("v").num(s.v, 3).key("i").num(s.i, 3).key("it").num(s.it, 3);
    else if (s.k == Kind::Rest) o.key("m").num(s.m, 2);
    else o.key("mode").str(s.res ? "res" : "cc").key("i").num(s.i, 3).key("vc").num(s.vc, 3);
    o.endObj();
  }
  o.endArr().endObj();
}

}  // namespace btc
