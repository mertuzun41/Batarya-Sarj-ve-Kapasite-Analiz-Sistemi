// RevC kartının bacakları ve ESP32-S3 çevre birimleri.
#pragma once
#include <Arduino.h>

#include "app.h"

namespace pin {
constexpr int kShunt = 1;   // R34, R35/C40 filtresinden sonra. ADC1_CH0
constexpr int kDis = 4;     // Q8, deşarj PWM
constexpr int kFan = 5;     // Q7
constexpr int kScl = 8;
constexpr int kSda = 9;
constexpr int kIntN = 10;
constexpr int kStatN = 11;
constexpr int kChgEn = 12;  // Q5: yüksek = CE düşük = şarja izin
constexpr int kBoot = 0;    // SW2
}  // namespace pin

// Şarj, yük ve fan çıkışlarını kapatır. setup() içindeki ilk iş.
void safePins();

class EspBoard : public btc::Board, public btc::I2cBus {
 public:
  void begin();
  bool adcCalibrated() const { return adcCal_; }

  btc::I2cBus& i2c() override { return *this; }
  void chgPin(bool on) override;
  void pwm(float duty) override;
  void pwmFreq(float khz) override;
  void fan(bool on) override;
  float shuntA() override;
  uint64_t ms() override;
  uint64_t epochMs() override;

  bool read(uint8_t reg, uint8_t* b, size_t n) override;
  bool write(uint8_t reg, const uint8_t* b, size_t n) override;

 private:
  float slope_ = 0.232f, offs_ = 0;  // ham sayı -> mV
  bool adcCal_ = false;
  uint32_t winUs_ = 1200;
};
