// Web sunucusu. Uzun süren gönderimler (canlı ölçüm ve CSV) ayrı görevde ve beklemesiz yapılır:
// yavaş bir tarayıcı, durdurma komutunun işlenmesini geciktiremez.
#pragma once
#include <esp_http_server.h>

#include <functional>

#include "app.h"

class Web {
 public:
  Web(btc::App& a, std::function<std::string()> host, std::function<void()> restart) : app_(a), host_(host), restart_(restart) { self_ = this; }
  bool begin();
  void streamer();  // Yayın görevinin döngüsü, geri dönmez
  int viewers();    // Canlı ölçüm alan tarayıcı sayısı

 private:
  struct Stream {
    int fd = -1;
    bool sse = false;
    btc::SseCur cur;
    std::string path, buf;
    size_t off = 0, len = 0, pos = 0;
    uint32_t sent = 0;
  };
  btc::App& app_;
  std::function<std::string()> host_;
  std::function<void()> restart_;
  httpd_handle_t hd_ = nullptr;
  std::mutex mx_;
  std::vector<Stream> st_;
  static Web* self_;

  static esp_err_t entry(httpd_req_t* r) { return self_->handle(r); }
  static void onClose(httpd_handle_t hd, int fd);
  esp_err_t handle(httpd_req_t* r);
  esp_err_t reply(httpd_req_t* r, const btc::Resp& x);
  esp_err_t open(httpd_req_t* r, Stream&& s, const std::string& head);
  esp_err_t page(httpd_req_t* r);
  esp_err_t ota(httpd_req_t* r);
  bool allowed(httpd_req_t* r);
};
