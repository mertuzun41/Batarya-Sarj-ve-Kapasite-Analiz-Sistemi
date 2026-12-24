// Sanal kart: gerçek denetim ve kayıt kodunu, benzetilmiş batarya ve BQ25798 ile bilgisayarda çalıştırır.
// Arayüz, kart olmadan http://127.0.0.1:8080 adresinden denenir. Çalıştırma: test\calistir.ps1 -Sanal
// Arıza denemek için adres çubuğundan: /sim?ntc=0  /sim?vin1=0  /sim?tb=60  /sim?bat=0  /sim?yuk=0  /sim?i2c=0  /sim?hucre=2  /sim?hiz=60
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <dirent.h>

#include <cstdio>
#include <list>

#include "sim.h"
using namespace sim;

namespace {
struct Client {
  SOCKET s;
  std::string in, out;
  bool sse = false, drop = false;
  SseCur cur;
};

std::string head(const std::string& in, const char* name) {
  const std::string key = std::string("\r\n") + name + ": ";
  size_t e = in.find("\r\n\r\n");
  for (size_t p = 0; p + key.size() < e; p++)
    if (_strnicmp(in.c_str() + p, key.c_str(), key.size()) == 0) { p += key.size(); return in.substr(p, in.find("\r\n", p) - p); }
  return "";
}
double nowSec() {
  static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
  LARGE_INTEGER c;
  QueryPerformanceCounter(&c);
  return double(c.QuadPart) / double(f.QuadPart);
}
}  // namespace

int main(int argc, char** argv) {
  setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 5) return 2;
  const std::string dir = argv[1], ui = argv[2];
  const int port = atoi(argv[3]);
  double speed = atof(argv[4]);
  mkdir(dir.c_str());

  SimBoard b;
  b.p.cells = 2;
  b.p.soc = 0.45f;
  b.allowWrongCells = true;
  FILETIME ft;
  GetSystemTimeAsFileTime(&ft);
  b.epoch0 = ((uint64_t(ft.dwHighDateTime) << 32 | ft.dwLowDateTime) / 10000 - 11644473600000ull) - b.t;
  SimSys sys(b);
  App app(b, sys, dir);
  app.begin(7200);

  WSADATA w;
  WSAStartup(MAKEWORD(2, 2), &w);
  SOCKET ls = socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in a = {};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // Yalnız bu bilgisayar
  a.sin_port = htons(u_short(port));
  u_long nb = 1;
  if (bind(ls, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || listen(ls, 16) != 0) { printf("%d numarali kapi kullanimda\n", port); return 1; }
  ioctlsocket(ls, FIONBIO, &nb);
  printf("Sanal kart hazir: http://127.0.0.1:%d  (kapatmak icin Ctrl+C)\n", port);

  std::list<Client> cs;
  double t0 = nowSec(), done = 0;
  uint64_t tickN = 0;
  while (!sys.restarted) {
    fd_set rd;
    FD_ZERO(&rd);
    FD_SET(ls, &rd);
    for (auto& c : cs) FD_SET(c.s, &rd);
    timeval tv = {0, 5000};
    select(0, &rd, nullptr, nullptr, &tv);
    if (FD_ISSET(ls, &rd)) {
      SOCKET s = accept(ls, nullptr, nullptr);
      if (s != INVALID_SOCKET) { ioctlsocket(s, FIONBIO, &nb); cs.push_back({s, "", "", false, false, {}}); }
    }
    for (auto& c : cs) {
      if (FD_ISSET(c.s, &rd)) {
        char buf[16384];
        int n = recv(c.s, buf, sizeof buf, 0);
        if (n > 0) c.in.append(buf, size_t(n));
        else if (n == 0 || WSAGetLastError() != WSAEWOULDBLOCK) c.drop = true;
      }
      const size_t e = c.in.find("\r\n\r\n");
      if (!c.drop && !c.sse && c.out.empty() && e != std::string::npos) {
        const size_t len = size_t(atol(head(c.in, "Content-Length").c_str()));
        if (c.in.size() >= e + 4 + len) {
          const std::string body = c.in.substr(e + 4, len), m = c.in.substr(0, c.in.find(' '));
          std::string url = c.in.substr(m.size() + 1, c.in.find(' ', m.size() + 1) - m.size() - 1), path = url.substr(0, url.find('?'));
          const std::string last = head(c.in, "Last-Event-ID");
          c.in.erase(0, e + 4 + len);
          Resp r;
          if (path == "/api/events") {
            c.sse = true;
            c.cur = app.sseOpen(uint32_t(strtoul(last.c_str(), nullptr, 10)));
            c.out = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-store\r\n\r\nretry: 2000\n\n";
          } else {
            if (path == "/") {
              r.type = "text/html; charset=utf-8";
              readFile(ui, r.body, 4000000);
            } else if (path == "/sim") {
              const size_t q = url.find('='), k = url.find('?');
              const std::string key = k == std::string::npos || q == std::string::npos ? "" : url.substr(k + 1, q - k - 1);
              const float v = q == std::string::npos ? 0 : float(atof(url.c_str() + q + 1));
              if (key == "ntc") b.p.ntc = v != 0;
              else if (key == "vin1") b.p.vin1 = v;
              else if (key == "vin2") b.p.vin2 = v;
              else if (key == "tb") b.p.tb = v;
              else if (key == "bat") b.p.bat = v != 0;
              else if (key == "yuk") b.p.loadOn = v != 0;
              else if (key == "i2c") b.p.i2cDead = v == 0;
              else if (key == "soc") b.p.soc = v;
              else if (key == "hucre") b.p.cells = std::max(1, std::min(4, int(v)));
              else if (key == "hiz") { speed = std::max(1.0f, std::min(600.0f, v)); }
              else r.code = 400;
              r.body = r.code == 200 ? "tamam" : "bilinmeyen";
            } else if (path == "/api/ota") {
              r.code = 400;
              r.body = "Sanal karta yazılım yüklenmez";
            } else {
              r = app.handle(m, path, body);
              if (!r.file.empty()) app.readChunk(r.file, 0, r.body, r.len);
            }
            c.out = "HTTP/1.1 " + std::to_string(r.code) + " X\r\nContent-Type: " + r.type + "\r\nCache-Control: no-store\r\nContent-Length: " + std::to_string(r.body.size()) + "\r\n\r\n" + r.body;
          }
        }
      }
      if (c.sse && c.out.empty()) c.out = app.sse(c.cur, 60000);
      while (!c.out.empty()) {
        int n = send(c.s, c.out.data(), int(std::min<size_t>(c.out.size(), 60000)), 0);
        if (n > 0) c.out.erase(0, size_t(n));
        else { if (WSAGetLastError() != WSAEWOULDBLOCK) c.drop = true; break; }
      }
    }
    int viewers = 0;
    for (auto c = cs.begin(); c != cs.end();) {
      if (c->drop) { closesocket(c->s); c = cs.erase(c); continue; }
      viewers += c->sse;
      ++c;
    }
    app.setLink(viewers > 0);
    const double t = nowSec();
    double due = (t - t0) * speed;
    t0 = t;
    done += std::min(due, 60.0);
    while (done >= 0.01) {
      done -= 0.01;
      b.step(0.01f);
      app.tick();
      if (++tickN % 10 == 0) app.recorder(b.t);
    }
  }
  return 0;
}
