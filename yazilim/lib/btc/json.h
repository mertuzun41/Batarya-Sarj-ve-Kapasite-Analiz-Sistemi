// Küçük JSON okuyucu ve yazıcı. Dış kütüphane gerektirmez, bilgisayarda da derlenir.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace btc {

struct JVal {
  enum Type : uint8_t { Null, Bool, Num, Str, Arr, Obj } type = Null;
  bool b = false;
  double n = 0;
  std::string s;
  std::vector<JVal> a;
  std::vector<std::pair<std::string, JVal>> o;

  const JVal* get(const char* k) const {
    if (type != Obj) return nullptr;
    for (auto p = o.rbegin(); p != o.rend(); ++p)  // Yinelenen anahtarda sonuncusu geçerli, tarayıcıdaki gibi
      if (p->first == k) return &p->second;
    return nullptr;
  }
};

class JParser {
 public:
  // Başarılıysa true. Derinlik 10 ile sınırlı, bozuk girdide yığın taşmaz.
  static bool parse(const std::string& t, JVal& out) {
    JParser p(t);
    if (!p.value(out, 0)) return false;
    p.ws();
    return p.i_ == t.size();
  }

 private:
  explicit JParser(const std::string& t) : t_(t) {}
  const std::string& t_;
  size_t i_ = 0;

  void ws() {
    while (i_ < t_.size() && (t_[i_] == ' ' || t_[i_] == '\n' || t_[i_] == '\r' || t_[i_] == '\t')) i_++;
  }
  bool lit(const char* w) {
    size_t n = strlen(w);
    if (t_.compare(i_, n, w) != 0) return false;
    i_ += n;
    return true;
  }
  static void utf8(std::string& s, uint32_t c) {
    if (c < 0x80) s += char(c);
    else if (c < 0x800) { s += char(0xC0 | c >> 6); s += char(0x80 | (c & 63)); }
    else if (c < 0x10000) { s += char(0xE0 | c >> 12); s += char(0x80 | (c >> 6 & 63)); s += char(0x80 | (c & 63)); }
    else { s += char(0xF0 | c >> 18); s += char(0x80 | (c >> 12 & 63)); s += char(0x80 | (c >> 6 & 63)); s += char(0x80 | (c & 63)); }
  }
  bool hex4(uint32_t& v) {
    if (i_ + 4 > t_.size()) return false;
    v = 0;
    for (int k = 0; k < 4; k++) {
      char c = t_[i_++];
      v <<= 4;
      if (c >= '0' && c <= '9') v |= c - '0';
      else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
      else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
      else return false;
    }
    return true;
  }
  bool str(std::string& s) {
    if (i_ >= t_.size() || t_[i_] != '"') return false;
    i_++;
    while (i_ < t_.size()) {
      char c = t_[i_++];
      if (c == '"') return true;
      if ((unsigned char)c < 0x20) return false;
      if (c != '\\') { s += c; continue; }
      if (i_ >= t_.size()) return false;
      c = t_[i_++];
      switch (c) {
        case 'n': s += '\n'; break;
        case 't': s += '\t'; break;
        case 'r': s += '\r'; break;
        case 'b': s += '\b'; break;
        case 'f': s += '\f'; break;
        case '"': case '\\': case '/': s += c; break;
        case 'u': {
          uint32_t v, w;
          if (!hex4(v)) return false;
          if (v >= 0xD800 && v < 0xDC00) {
            if (i_ + 2 > t_.size() || t_[i_] != '\\' || t_[i_ + 1] != 'u') return false;
            i_ += 2;
            if (!hex4(w) || w < 0xDC00 || w > 0xDFFF) return false;
            v = 0x10000 + ((v - 0xD800) << 10) + (w - 0xDC00);
          } else if (v >= 0xDC00 && v < 0xE000) return false;
          if (v == 0) return false;
          utf8(s, v);
          break;
        }
        default: return false;
      }
    }
    return false;
  }
  bool value(JVal& v, int depth) {
    if (depth > 10) return false;
    ws();
    if (i_ >= t_.size()) return false;
    char c = t_[i_];
    if (c == '{') {
      v.type = JVal::Obj;
      i_++;
      ws();
      if (i_ < t_.size() && t_[i_] == '}') { i_++; return true; }
      for (;;) {
        ws();
        std::string k;
        if (!str(k)) return false;
        ws();
        if (i_ >= t_.size() || t_[i_++] != ':') return false;
        v.o.emplace_back(std::move(k), JVal());
        if (!value(v.o.back().second, depth + 1)) return false;
        ws();
        if (i_ >= t_.size()) return false;
        c = t_[i_++];
        if (c == '}') return true;
        if (c != ',') return false;
      }
    }
    if (c == '[') {
      v.type = JVal::Arr;
      i_++;
      ws();
      if (i_ < t_.size() && t_[i_] == ']') { i_++; return true; }
      for (;;) {
        v.a.emplace_back();
        if (!value(v.a.back(), depth + 1)) return false;
        ws();
        if (i_ >= t_.size()) return false;
        c = t_[i_++];
        if (c == ']') return true;
        if (c != ',') return false;
      }
    }
    if (c == '"') { v.type = JVal::Str; return str(v.s); }
    if (c == 't') { v.type = JVal::Bool; v.b = true; return lit("true"); }
    if (c == 'f') { v.type = JVal::Bool; return lit("false"); }
    if (c == 'n') return lit("null");
    size_t st = i_;
    if (c == '-') i_++;
    size_t d = i_;
    while (i_ < t_.size() && ((t_[i_] >= '0' && t_[i_] <= '9') || t_[i_] == '.' || t_[i_] == 'e' || t_[i_] == 'E' || t_[i_] == '+' || t_[i_] == '-')) i_++;
    if (i_ == d || i_ - st > 40 || t_[d] < '0' || t_[d] > '9') return false;
    std::string num = t_.substr(st, i_ - st);
    char* e = nullptr;
    v.type = JVal::Num;
    v.n = strtod(num.c_str(), &e);
    return e && *e == 0 && std::isfinite(v.n);
  }
};

class JOut {
 public:
  std::string s;

  JOut& key(const char* k) { sep(); quote(k); s += ':'; first_ = true; return *this; }
  JOut& obj() { sep(); s += '{'; first_ = true; return *this; }
  JOut& endObj() { s += '}'; first_ = false; return *this; }
  JOut& arr() { sep(); s += '['; first_ = true; return *this; }
  JOut& endArr() { s += ']'; first_ = false; return *this; }
  JOut& str(const std::string& v) { sep(); quote(v); first_ = false; return *this; }
  JOut& boolean(bool v) { sep(); s += v ? "true" : "false"; first_ = false; return *this; }
  JOut& null() { sep(); s += "null"; first_ = false; return *this; }
  // NaN ve sonsuz "null" olur. Sondaki sıfırlar atılır.
  JOut& num(double v, int dec = 6) {
    if (!std::isfinite(v)) return null();
    sep();
    char b[48];
    int n = snprintf(b, sizeof b, "%.*f", dec, v);
    if (dec > 0) {
      while (n > 1 && b[n - 1] == '0') n--;
      if (b[n - 1] == '.') n--;
      b[n] = 0;
    }
    s += strcmp(b, "-0") == 0 ? "0" : b;
    first_ = false;
    return *this;
  }
  JOut& raw(const std::string& v) { sep(); s += v; first_ = false; return *this; }

 private:
  bool first_ = true;
  void sep() {
    if (!first_) s += ',';
    first_ = false;
  }
  void quote(const std::string& v) {
    s += '"';
    for (unsigned char c : v) {
      if (c == '"' || c == '\\') { s += '\\'; s += char(c); }
      else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); s += b; }
      else s += char(c);
    }
    s += '"';
  }
};

}  // namespace btc
