#include "web.h"

#include <Arduino.h>
#include <Update.h>
#include <lwip/sockets.h>

#include "ui_gz.h"

using btc::Resp;

Web* Web::self_ = nullptr;

namespace {
constexpr size_t kMaxBody = 48 * 1024, kMaxStreams = 6;
// Yüklenen dosyada aranır: başka bir projenin yazılımı bu karta yüklenemez.
const char kMarker[] = "BATARYA-TEST-CIHAZI/REVC/N16R8";

const char* statusLine(int c) {
  switch (c) {
    case 200: return "200 OK";
    case 304: return "304 Not Modified";
    case 400: return "400 Bad Request";
    case 403: return "403 Forbidden";
    case 404: return "404 Not Found";
    case 409: return "409 Conflict";
    case 413: return "413 Payload Too Large";
    case 503: return "503 Service Unavailable";
    default: return "500 Internal Server Error";
  }
}
Resp err(int code, const std::string& m) {
  Resp r;
  r.code = code;
  r.body = m;
  return r;
}
std::string header(httpd_req_t* r, const char* k) {
  const size_t n = httpd_req_get_hdr_value_len(r, k);
  if (!n || n > 300) return "";
  std::string s(n + 1, 0);
  if (httpd_req_get_hdr_value_str(r, k, &s[0], n + 1) != ESP_OK) return "";
  s.resize(n);
  return s;
}
}  // namespace

bool Web::begin() {
  httpd_config_t c = HTTPD_DEFAULT_CONFIG();
  c.stack_size = 14336;
  c.core_id = 0;
  c.max_open_sockets = 11;
  c.lru_purge_enable = true;
  c.send_wait_timeout = 3;
  c.recv_wait_timeout = 3;
  c.uri_match_fn = httpd_uri_match_wildcard;
  c.close_fn = onClose;
  if (httpd_start(&hd_, &c) != ESP_OK) return false;
  for (httpd_method_t m : {HTTP_GET, HTTP_PUT, HTTP_POST, HTTP_DELETE}) {
    httpd_uri_t u = {};
    u.uri = "/*";
    u.method = m;
    u.handler = entry;
    if (httpd_register_uri_handler(hd_, &u) != ESP_OK) return false;
  }
  return true;
}

// Başka bir sitenin, aynı tarayıcı üzerinden karta komut göndermesini engeller.
bool Web::allowed(httpd_req_t* r) {
  std::string h = header(r, "Host"), o = header(r, "Origin");
  if (h.empty()) return false;
  if (!o.empty() && o != "http://" + h) return false;
  const size_t p = h.find(':');
  if (p != std::string::npos) h.resize(p);
  for (char& ch : h) ch = char(tolower(ch));
  if (h.find_first_not_of("0123456789.") == std::string::npos) return true;
  const std::string n = host_();
  return h == n || h.compare(0, n.size() + 1, n + ".") == 0;
}

esp_err_t Web::reply(httpd_req_t* r, const Resp& x) {
  httpd_resp_set_status(r, statusLine(x.code));
  httpd_resp_set_type(r, x.type);
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  httpd_resp_set_hdr(r, "X-Content-Type-Options", "nosniff");
  return httpd_resp_send(r, x.body.data(), x.body.size());
}

esp_err_t Web::page(httpd_req_t* r) {
  httpd_resp_set_hdr(r, "ETag", kUiTag);
  httpd_resp_set_hdr(r, "Cache-Control", "no-cache");
  httpd_resp_set_hdr(r, "X-Frame-Options", "DENY");
  if (header(r, "If-None-Match") == kUiTag) {
    httpd_resp_set_status(r, statusLine(304));
    return httpd_resp_send(r, nullptr, 0);
  }
  httpd_resp_set_type(r, "text/html; charset=utf-8");
  httpd_resp_set_hdr(r, "Content-Encoding", "gzip");
  return httpd_resp_send(r, reinterpret_cast<const char*>(kUiGz), sizeof kUiGz);
}

esp_err_t Web::handle(httpd_req_t* r) {
  std::string path = r->uri;
  const size_t q = path.find('?');
  if (q != std::string::npos) path.resize(q);
  const char* m = r->method == HTTP_GET ? "GET" : r->method == HTTP_PUT ? "PUT" : r->method == HTTP_POST ? "POST" : "DELETE";
  if (!allowed(r)) {
    reply(r, err(403, "Bu adresten gelen istek kabul edilmiyor"));
    return ESP_FAIL;
  }
  if (r->method == HTTP_GET) {
    if (path == "/" || path == "/index.html") return page(r);
    if (path == "/api/events") {
      Stream s;
      s.sse = true;
      s.cur = app_.sseOpen(uint32_t(strtoul(header(r, "Last-Event-ID").c_str(), nullptr, 10)));
      return open(r, std::move(s), "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-store\r\nConnection: keep-alive\r\n\r\nretry: 2000\n\n");
    }
  }
  if (path == "/api/ota" && r->method == HTTP_POST) return ota(r);

  std::string body;
  if (r->content_len > kMaxBody) {
    reply(r, err(413, "İstek çok büyük"));
    return ESP_FAIL;
  }
  body.resize(r->content_len);
  for (size_t got = 0; got < body.size();) {
    const int n = httpd_req_recv(r, &body[got], body.size() - got);
    if (n <= 0) return ESP_FAIL;
    got += n;
  }
  Resp x = app_.handle(m, path, body);
  if (x.file.empty()) return reply(r, x);
  Stream s;
  s.path = x.file;
  s.len = x.len;
  return open(r, std::move(s), std::string("HTTP/1.1 200 OK\r\nContent-Type: ") + x.type + "\r\nCache-Control: no-store\r\nContent-Length: " + std::to_string(x.len) + "\r\n\r\n");
}

esp_err_t Web::open(httpd_req_t* r, Stream&& s, const std::string& head) {
  {
    std::lock_guard<std::mutex> l(mx_);
    if (st_.size() < kMaxStreams) {
      s.fd = httpd_req_to_sockfd(r);
      s.buf = head;
      s.sent = millis();
      st_.push_back(std::move(s));
      return ESP_OK;
    }
  }
  return reply(r, err(503, "Çok fazla tarayıcı bağlı"));
}

// Soketi kapatan tek yer. Kilit, yayın görevinin kapanmış sokete yazmasını önler.
void Web::onClose(httpd_handle_t, int fd) {
  std::lock_guard<std::mutex> l(self_->mx_);
  for (auto s = self_->st_.begin(); s != self_->st_.end(); ++s)
    if (s->fd == fd) { self_->st_.erase(s); break; }
  close(fd);
}

int Web::viewers() {
  std::lock_guard<std::mutex> l(mx_);
  int n = 0;
  for (auto& s : st_) n += s.sse;
  return n;
}

void Web::streamer() {
  uint32_t lru = 0;
  for (;;) {
    const uint32_t now = millis();
    const bool touch = now - lru > 4000;
    if (touch) lru = now;
    bool busy = false;
    {
      std::lock_guard<std::mutex> l(mx_);
      for (size_t k = 0; k < st_.size();) {
        Stream& s = st_[k];
        bool dead = false, done = false;
        for (int rep = 0; rep < 4 && !dead && !done; rep++) {
          if (s.pos >= s.buf.size()) {
            s.buf.clear();
            s.pos = 0;
            if (s.sse) {
              s.buf = app_.sse(s.cur, 3000);
              if (s.buf.empty() && now - s.sent > 10000) s.buf = ": \n\n";
              if (s.buf.empty()) break;
            } else if (s.off < s.len) {
              const size_t n = std::min<size_t>(8192, s.len - s.off);
              if (!app_.readChunk(s.path, s.off, s.buf, n)) { dead = true; break; }
              s.off += n;
            } else {
              done = true;
              break;
            }
          }
          const int n = send(s.fd, s.buf.data() + s.pos, s.buf.size() - s.pos, MSG_DONTWAIT);
          if (n > 0) {
            s.pos += n;
            s.sent = now;
            busy |= !s.sse;
          } else {
            if (errno != EAGAIN && errno != EWOULDBLOCK) dead = true;
            else if (now - s.sent > 20000) dead = true;
            busy |= !s.sse;
            break;
          }
        }
        if (dead) httpd_sess_trigger_close(hd_, s.fd);
        else if (touch && !done)
          httpd_queue_work(hd_, [](void* a) { httpd_sess_update_lru_counter(self_->hd_, int(intptr_t(a))); }, reinterpret_cast<void*>(intptr_t(s.fd)));
        if (dead || done) st_.erase(st_.begin() + k);
        else k++;
      }
    }
    vTaskDelay(pdMS_TO_TICKS(busy ? 2 : 40));
  }
}

esp_err_t Web::ota(httpd_req_t* r) {
  std::string why;
  const size_t len = r->content_len;
  if (len < 100000 || len > 0x300000) {
    reply(r, err(400, "Dosya boyutu yazılım dosyasına uymuyor"));
    return ESP_FAIL;
  }
  if (!app_.beginOta(why)) {
    reply(r, err(409, why));
    return ESP_FAIL;
  }
  auto fail = [&](int code, const std::string& m) {
    Update.abort();
    app_.endOta();
    app_.addLog(btc::LogK::Err, "Yazılım yüklenemedi: " + m);
    reply(r, err(code, m));
    return ESP_FAIL;
  };
  const size_t kM = sizeof kMarker - 1, kBuf = 4096;
  std::vector<uint8_t> b(kM + kBuf);
  size_t got = 0, keep = 0;
  bool found = false;
  int idle = 0;
  while (got < len) {
    const int n = httpd_req_recv(r, reinterpret_cast<char*>(&b[keep]), std::min(kBuf, len - got));
    if (n == HTTPD_SOCK_ERR_TIMEOUT && ++idle < 5) continue;
    if (n <= 0) return fail(400, "Dosyanın tamamı gelmedi");
    idle = 0;
    if (got == 0) {
      // Görüntü başlığı: sihirli bayt 0xE9, 12. baytta işlemci kimliği (ESP32-S3 = 9)
      if (n < 16 || b[0] != 0xE9 || b[12] != 9) return fail(400, "Bu dosya ESP32-S3 yazılımı değil");
      if (!Update.begin(len, U_FLASH)) return fail(500, Update.errorString());
    }
    if (Update.write(&b[keep], n) != size_t(n)) return fail(500, Update.errorString());
    got += n;
    const size_t have = keep + n;
    if (!found) found = std::search(b.begin(), b.begin() + have, kMarker, kMarker + kM) != b.begin() + have;
    keep = std::min(have, kM - 1);
    memmove(&b[0], &b[have - keep], keep);
  }
  if (!found) return fail(400, "Bu dosya bu kartın yazılımı değil");
  if (!Update.end(true)) return fail(500, Update.errorString());
  app_.addLog(btc::LogK::Info, "Yeni yazılım yüklendi, kart yeniden başlıyor");
  Resp ok;
  ok.type = "application/json";
  ok.body = "{}";
  const esp_err_t e = reply(r, ok);
  restart_();
  return e;
}
