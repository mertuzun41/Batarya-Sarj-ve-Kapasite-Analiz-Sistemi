// Wi-Fi: kendi ağını açar, var olan ağa katılır veya testte tamamen kapanır.
#pragma once
#include <Arduino.h>

#include "app.h"

class Net {
 public:
  void begin(btc::App* a) { app_ = a; }
  void loop();                             // Ana döngüden çağrılır
  void changed() { reloadAt_ = millis() | 1; }  // Ayar değişti. Yanıt gidebilsin diye biraz sonra uygulanır.
  void off();

  std::string ip() const;
  bool rssi(int& v) const;
  std::string host();  // Bu ada gelen istekler kabul edilir

 private:
  btc::App* app_ = nullptr;
  decltype(btc::Config::net) cfg_;
  volatile uint32_t reloadAt_ = 0;
  bool on_ = false, ap_ = false, up_ = false, first_ = true;
  uint32_t tryAt_ = 0, downAt_ = 0, idleAt_ = 0;
  std::mutex mx_;

  void start();
  void startAp();
  void mdns();
};
