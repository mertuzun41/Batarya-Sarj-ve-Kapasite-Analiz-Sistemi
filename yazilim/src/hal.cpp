#include "hal.h"

#include <Wire.h>
#include <driver/adc.h>
#include <esp_adc_cal.h>
#include <esp_timer.h>
#include <sys/time.h>

namespace {
constexpr uint8_t kBqAddr = 0x6B;
constexpr int kPwmCh = 0, kPwmBits = 11;
}  // namespace

void safePins() {
  // Önce seviye, sonra yön: çıkışa dönerken bile yüksek darbe oluşmaz.
  for (int p : {pin::kChgEn, pin::kDis, pin::kFan}) {
    digitalWrite(p, LOW);
    pinMode(p, OUTPUT);
    digitalWrite(p, LOW);
  }
}

void EspBoard::begin() {
  pinMode(pin::kIntN, INPUT);
  pinMode(pin::kStatN, INPUT);
  pinMode(pin::kBoot, INPUT);

  Wire.begin(pin::kSda, pin::kScl, 400000);
  Wire.setTimeOut(25);  // Flash yazılırken I2C kesmesi gecikebilir

  ledcSetup(kPwmCh, 5000, kPwmBits);
  ledcWrite(kPwmCh, 0);
  ledcAttachPin(pin::kDis, kPwmCh);

  adc1_config_width(ADC_WIDTH_BIT_12);
  adc1_config_channel_atten(ADC1_CHANNEL_0, ADC_ATTEN_DB_0);
  // Fabrika kalibrasyonu 1 mV'a yuvarlar, bu da 10 mA eder. Ortalamanın çözünürlüğü kaybolmasın diye
  // 0–350 mV aralığına en küçük karelerle doğru uydurulur.
  esp_adc_cal_characteristics_t ch = {};
  esp_adc_cal_characterize(ADC_UNIT_1, ADC_ATTEN_DB_0, ADC_WIDTH_BIT_12, 1100, &ch);
  double n = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
  for (int r = 40; r <= 1500; r += 4) {
    const double y = esp_adc_cal_raw_to_voltage(r, &ch);
    n++; sx += r; sy += y; sxx += double(r) * r; sxy += r * y;
  }
  const double g = (n * sxy - sx * sy) / (n * sxx - sx * sx), o = (sy - g * sx) / n;
  if (g > 0.18 && g < 0.30 && o > -30 && o < 30) {
    slope_ = float(g);
    offs_ = float(o);
    adcCal_ = true;
  }
}

void EspBoard::chgPin(bool on) { digitalWrite(pin::kChgEn, on ? HIGH : LOW); }
void EspBoard::fan(bool on) { digitalWrite(pin::kFan, on ? HIGH : LOW); }

void EspBoard::pwm(float d) {
  const int top = (1 << kPwmBits) - 1;  // ledcWrite en büyük değerde çıkışı sürekli açık tutar
  ledcWrite(kPwmCh, d > 0 ? uint32_t(std::min(1.0f, d) * top + 0.5f) : 0);
}

void EspBoard::pwmFreq(float khz) {
  ledcWrite(kPwmCh, 0);
  ledcSetup(kPwmCh, khz * 1000, kPwmBits);
  ledcWrite(kPwmCh, 0);
  // Ölçüm penceresi PWM periyodunun tam katı: kontrol döngüsü PWM ile aynı saatten çalıştığı için
  // yarım periyot kalırsa dalgalanma sabit bir ölçüm hatasına dönüşür.
  const float T = 1000.0f / khz;
  winUs_ = uint32_t(std::ceil(1200.0f / T) * T + 0.5f);
}

float EspBoard::shuntA() {
  const int64_t t0 = esp_timer_get_time();
  uint32_t sum = 0, n = 0;
  do {
    const int r = adc1_get_raw(ADC1_CHANNEL_0);
    if (r < 0) return NAN;
    sum += r;
    n++;
  } while (esp_timer_get_time() - t0 < winUs_);
  const float mv = float(sum) / n * slope_ + offs_;
  return mv / 1000 / btc::hw::kRsh;
}

uint64_t EspBoard::ms() { return uint64_t(esp_timer_get_time() / 1000); }

uint64_t EspBoard::epochMs() {
  timeval tv;
  gettimeofday(&tv, nullptr);
  return uint64_t(tv.tv_sec) * 1000 + tv.tv_usec / 1000;
}

bool EspBoard::read(uint8_t reg, uint8_t* b, size_t n) {
  Wire.beginTransmission(kBqAddr);
  Wire.write(reg);
  if (Wire.endTransmission(true) != 0) return false;
  if (Wire.requestFrom(kBqAddr, n, true) != n) return false;
  for (size_t i = 0; i < n; i++) b[i] = uint8_t(Wire.read());
  return true;
}

bool EspBoard::write(uint8_t reg, const uint8_t* b, size_t n) {
  Wire.beginTransmission(kBqAddr);
  Wire.write(reg);
  Wire.write(b, n);
  return Wire.endTransmission(true) == 0;
}
