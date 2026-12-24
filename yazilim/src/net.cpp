#include "net.h"

#include <ESPmDNS.h>
#include <WiFi.h>

using btc::LogK;

void Net::loop() {
  const uint32_t now = millis();
  const bool want = app_->wifiWanted();
  if (reloadAt_ && now - reloadAt_ > 800) {
    reloadAt_ = 0;
    off();
  }
  if (want && !on_) return start();
  if (!want && on_) return off();
  if (!on_ || cfg_.mode == "ap") return;

  const bool up = WiFi.status() == WL_CONNECTED;
  if (up != up_) {
    up_ = up;
    if (up) {
      WiFi.setAutoReconnect(true);
      mdns();
      app_->addLog(LogK::Info, "Wi-Fi bağlandı: " + std::string(WiFi.localIP().toString().c_str()));
    } else {
      downAt_ = tryAt_ = now;
      app_->addLog(LogK::Warn, "Wi-Fi bağlantısı koptu, yeniden deneniyor");
    }
  }
  const bool guest = ap_ && WiFi.softAPgetStationNum() > 0;
  if (guest || !up) idleAt_ = now;
  if (up) {
    // Ağ geri geldi: yedek olarak açılan kendi ağını, kimse kullanmıyorsa kapat.
    if (ap_ && now - idleAt_ > 60000) {
      WiFi.softAPdisconnect(true);
      ap_ = false;
    }
    return;
  }
  if (cfg_.mode == "fallback" && !ap_ && now - downAt_ > 25000) {
    // Sürekli tarama, kartın kendi ağındaki bağlantıyı da keser.
    WiFi.setAutoReconnect(false);
    startAp();
    app_->addLog(LogK::Warn, "Ağa bağlanılamadı, kart kendi ağını açtı: " + cfg_.ap);
  }
  if (now - tryAt_ > 20000 && !guest) {
    tryAt_ = now;
    WiFi.disconnect();
    WiFi.begin(cfg_.ssid.c_str(), cfg_.pass.empty() ? nullptr : cfg_.pass.c_str());
  }
}

void Net::start() {
  auto c = app_->settings().cfg.net;
  {
    std::lock_guard<std::mutex> l(mx_);
    cfg_ = c;
  }
  on_ = true;
  up_ = ap_ = false;
  if (first_) {
    first_ = false;
    WiFi.persistent(false);
  }
  WiFi.setHostname(c.host.c_str());
  if (c.mode == "ap") {
    startAp();
    return;
  }
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.begin(c.ssid.c_str(), c.pass.empty() ? nullptr : c.pass.c_str());
  downAt_ = tryAt_ = millis();
}

void Net::startAp() {
  WiFi.mode(cfg_.mode == "ap" ? WIFI_AP : WIFI_AP_STA);
  WiFi.setSleep(false);
  ap_ = WiFi.softAP(cfg_.ap.c_str(), cfg_.apPass.c_str(), 1, 0, 4);
  if (!ap_) app_->addLog(LogK::Err, "Kartın Wi-Fi ağı açılamadı");
  mdns();
}

void Net::mdns() {
  MDNS.end();
  if (MDNS.begin(cfg_.host.c_str())) MDNS.addService("http", "tcp", 80);
}

void Net::off() {
  if (on_) {
    MDNS.end();
    WiFi.softAPdisconnect(true);
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }
  on_ = ap_ = up_ = false;
}

std::string Net::ip() const {
  const IPAddress a = WiFi.status() == WL_CONNECTED ? WiFi.localIP() : ap_ ? WiFi.softAPIP() : IPAddress();
  return a == IPAddress() ? "" : a.toString().c_str();
}

bool Net::rssi(int& v) const {
  if (WiFi.status() != WL_CONNECTED) return false;
  v = WiFi.RSSI();
  return true;
}

std::string Net::host() {
  std::lock_guard<std::mutex> l(mx_);
  return cfg_.host;
}
