// Batarya Test Cihazı RevC, ESP32-S3-WROOM-1 N16R8
//
// Görevler:
//   denetim  çekirdek 1, öncelik 20: 10 ms'de bir akım denetimi ve korumalar
//   httpd    çekirdek 0, öncelik 5 : istekler
//   yayin    çekirdek 0, öncelik 4 : canlı ölçüm ve CSV gönderimi
//   kayit    çekirdek 0, öncelik 3 : ölçümleri flash'a yazar
//   loop     çekirdek 1, öncelik 1 : Wi-Fi, BOOT tuşu, seri konsol
#include <Arduino.h>
#include <LittleFS.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_task_wdt.h>
#include <sys/time.h>

#include "hal.h"
#include "net.h"
#include "web.h"

using btc::LogK;

// Yeni yüklenen yazılım, çalıştığı görülmeden kalıcı sayılmaz. Açılamazsa önceki sürüme dönülür.
extern "C" bool verifyRollbackLater() { return true; }

namespace {
constexpr const char* kFs = "/fs";
constexpr const char* kPart = "kayit";

EspBoard board;
Net net;
volatile uint32_t restartAt = 0;
volatile uint32_t beat = 0;

struct EspSys : btc::Sys {
  void restart() override { restartAt = millis() | 1; }
  void netChanged() override { net.changed(); }
  uint64_t epochMs() override { return board.epochMs(); }
  bool epochSet() override { return board.epochMs() > 1600000000000ull; }
  void setEpoch(uint64_t ms) override {
    timeval tv;
    tv.tv_sec = time_t(ms / 1000);
    tv.tv_usec = suseconds_t(ms % 1000 * 1000);
    settimeofday(&tv, nullptr);
  }
  void devInfo(btc::JOut& o) override {
    const std::string ip = net.ip();
    int r;
    o.key("ip");
    if (ip.empty()) o.null(); else o.str(ip);
    o.key("rssi");
    if (net.rssi(r)) o.num(r, 0); else o.null();
    o.key("up").num(double(board.ms() / 1000), 0);
  }
  uint64_t freeBytes() override {
    const size_t t = LittleFS.totalBytes(), u = LittleFS.usedBytes();
    return t > u ? t - u : 0;
  }
} sys;

btc::App* app;
Web* web;

// Yalnız hiç kullanılmamış alan kendiliğinden biçimlendirilir. Bozuk alan silinmez, kayıtlar kurtarılabilir kalır.
bool mountFs() {
  if (LittleFS.begin(false, kFs, 10, kPart)) return true;
  const esp_partition_t* p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, kPart);
  if (!p) return false;
  uint32_t b[64];
  for (size_t off = 0; off < 8192; off += sizeof b) {
    if (esp_partition_read(p, off, b, sizeof b) != ESP_OK) return false;
    for (uint32_t w : b)
      if (w != 0xFFFFFFFFu) return false;
  }
  Serial.println("Kayit alani ilk kez hazirlaniyor");
  return LittleFS.begin(true, kFs, 10, kPart);
}

const char* resetReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_PANIC: return "yazılım hatası";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "gözetim zaman aşımı";
    case ESP_RST_BROWNOUT: return "3,3 V beslemesi düştü";
    default: return nullptr;
  }
}

void controlTask(void*) {
  esp_task_wdt_add(nullptr);
  TickType_t w = xTaskGetTickCount();
  for (;;) {
    app->tick();
    esp_task_wdt_reset();
    beat = beat + 1;
    if (xTaskGetTickCount() - w > pdMS_TO_TICKS(50)) w = xTaskGetTickCount();  // Gecikmeyi arka arkaya çalışarak kapatma
    vTaskDelayUntil(&w, pdMS_TO_TICKS(10));
  }
}
void recorderTask(void*) {
  for (;;) {
    app->recorder(board.ms());
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}
void streamTask(void*) { web->streamer(); }

// Test sürerken basmak testi durdurur. Boştayken 5 s basılı tutmak ağ ayarını sıfırlar.
void bootButton() {
  static uint32_t since = 0;
  static bool used = false;
  if (digitalRead(pin::kBoot) == HIGH) { since = 0; used = false; return; }
  const uint32_t now = millis();
  if (!since) since = now | 1;
  if (used || now - since < 40) return;
  if (app->testActive()) {
    app->localStop("Test, karttaki BOOT tuşuyla durduruldu");
    used = true;
  } else if (now - since > 5000) {
    app->resetNet();
    used = true;
  }
}

void command(Stream& s, String c) {
  c.trim();
  c.toLowerCase();
  if (c == "durum") {
    s.println(app->statusLine().c_str());
    s.printf("ag: %s  bos kayit: %u kB  bos bellek: %u kB  yazilim: %s\n", net.ip().c_str(), unsigned(sys.freeBytes() / 1024), unsigned(ESP.getFreeHeap() / 1024), btc::kFwVersion);
  } else if (c == "dur") {
    app->localStop("Test, seri konsoldan durduruldu");
    s.println("Cikislar kapali");
  } else if (c == "agsifirla") {
    if (app->testActive()) { s.println("Once testi durdur"); return; }
    app->resetNet();
    s.println("Ag ayari fabrika degerine dondu");
  } else if (c == "bicimlendir evet") {
    std::string why;
    if (!app->beginOta(why)) { s.println("Once testi durdur"); return; }
    s.println("Tum kayit ve ayarlar siliniyor");
    LittleFS.end();
    s.println(LittleFS.format() ? "Bitti, kart yeniden basliyor" : "Basarisiz");
    sys.restart();
  } else if (c.length()) {
    s.println("Komutlar: durum, dur, agsifirla, bicimlendir evet (kayitlari ve ayarlari siler)");
  }
}

void console(Stream& s, String& line) {
  while (s.available()) {
    const char c = char(s.read());
    if (c == '\n' || c == '\r') {
      if (line.length()) command(s, line);
      line = "";
    } else if (line.length() < 40) {
      line += c;
    }
  }
}
}  // namespace

void setup() {
  safePins();
  Serial.setTxTimeoutMs(0);  // USB'de dinleyen yoksa bekleme
  Serial.begin(115200);
  Serial0.begin(115200);
  board.begin();
  const bool fs = mountFs();
  app = new btc::App(board, sys, kFs);
  // Bağlantı kopunca eksik ölçümler bu bellekten yeniden gönderilir: 7200 ölçüm = 2 saat.
  app->begin(psramFound() ? 7200 : 200);
  if (!fs) app->addLog(LogK::Err, "Kayıt alanı bozuk. Seri konsolda 'bicimlendir evet' yazmak alanı ve ayarları siler");
  if (!psramFound()) app->addLog(LogK::Warn, "PSRAM bulunamadı");
  if (!board.adcCalibrated()) app->addLog(LogK::Warn, "ESP32 fabrika ADC kalibrasyonu yok. Yük akımını kalibre etmeden kullanma");
  if (const char* r = resetReason()) app->addLog(LogK::Err, std::string("Kart beklenmedik şekilde yeniden başladı: ") + r);

  net.begin(app);
  web = new Web(*app, [] { return net.host(); }, [] { sys.restart(); });
  bool ok = xTaskCreatePinnedToCore(controlTask, "denetim", 10240, nullptr, 20, nullptr, 1) == pdPASS;
  ok &= xTaskCreatePinnedToCore(recorderTask, "kayit", 8192, nullptr, 3, nullptr, 0) == pdPASS;
  net.loop();  // TCP/IP yığını web sunucusundan önce başlamalı
  ok &= web->begin();
  ok &= xTaskCreatePinnedToCore(streamTask, "yayin", 8192, nullptr, 4, nullptr, 0) == pdPASS;
  if (!ok) app->addLog(LogK::Err, "Kart görevlerinden biri başlatılamadı");
  Serial.printf("Batarya test cihazi %s, RevC\n", btc::kFwVersion);

  // Yeni yazılım 10 s sorunsuz çalıştıysa kalıcı yap.
  const uint32_t b0 = beat, t0 = millis();
  while (millis() - t0 < 10000) loop();
  if (ok && beat - b0 > 500) esp_ota_mark_app_valid_cancel_rollback();
}

void loop() {
  static uint32_t link = 0;
  static String l1, l2;
  net.loop();
  bootButton();
  console(Serial, l1);
  console(Serial0, l2);
  if (millis() - link > 500) {
    link = millis();
    app->setLink(web->viewers() > 0);
  }
  if (restartAt && millis() - restartAt > 900) {
    app->localStop("Kart yeniden başlatılıyor");
    delay(400);  // Kayıt görevi dosyayı kapatsın
    safePins();
    net.off();
    ESP.restart();
  }
  delay(20);
}
