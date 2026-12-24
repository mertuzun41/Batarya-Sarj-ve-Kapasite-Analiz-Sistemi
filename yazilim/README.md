# Batarya Test Cihazı RevC yazılımı

ESP32-S3-WROOM-1 N16R8 için. Arayüzü (`../arayuz/index.html`) kendi içinde taşır; derlerken kendiliğinden eklenir. Dış kütüphane kullanmaz.

**Durum:** Bilgisayarda benzetilmiş kartla test edildi, ESP32-S3 için derleniyor. Gerçek kartta hiç çalıştırılmadı.

## Derleme ve yükleme

VS Code'daki PlatformIO ile `yazilim` klasörünü aç, Build ve Upload düğmelerini kullan. Komut satırından:

```powershell
& "$env:USERPROFILE\.platformio\penv\Scripts\pio.exe" run -d yazilim -t upload
```

Bilgisayar kartı görmezse BOOT basılıyken RESET'e kısa bas, sonra BOOT'u bırak ve yeniden yükle. Sonraki sürümler arayüzden de yüklenir: Ayarlar, Cihaz, Yazılım güncelleme. Dosya: `yazilim/.pio/build/kart/firmware.bin`. Yeni sürüm açılamazsa kart önceki sürüme döner.

## İlk çalıştırma

Sırayı bozma. Batarya 6. adıma kadar bağlı olmasın.

1. Enerjisizken lehim köprülerini ve J1, J2, J3 kutuplarını multimetreyle kontrol et.
2. Yalnız USB-C tak. 3,3 V hattını ölç, sonra yazılımı yükle.
3. Telefon veya bilgisayarla `Batarya-Test` ağına bağlan. Parola `batarya1234`, adres `http://192.168.4.1` veya `http://batarya.local`. Parolayı Ayarlar, Ağ ve kayıt bölümünden değiştir.
4. Test yokken GPIO12 ve GPIO4'ün 0 V olduğunu ölç.
5. J4'e NTC'yi, J1'e akımı 0,3 A ile sınırlı 15 V kaynağı bağla. Panelde giriş gerilimi ve sıcaklık doğru görünmeli. Ayarlar, Cihaz bölümünde **Karttan oku** de; bütün yazmaçlar yeşil olmalı.
6. BMS'li paketi J3'e bağla. Batarya sayfasında hücre sayısını paketin etiketinden seç. Gerilimi multimetreyle karşılaştır ve kalibre et.
7. 0,2 A deşarjla başla. Akımı ampermetreyle karşılaştır ve kalibre et. Q8, R34 ve yük direncinin ısısını izle.
8. Test sürerken şunları dene, her birinde akım kesilmeli: Durdur düğmesi, karttaki BOOT tuşu, NTC'yi çıkarmak, RESET.
9. Aynı denemeleri 0,2 A şarjda yap, ek olarak J1'i kes.

İlk tam çevrimlerde kartın başından ayrılma.

## Kart üzerinde

- **BOOT tuşu:** Test sürerken basınca testi durdurur. Test yokken 5 saniye basılı tutmak ağ ayarını fabrika değerine döndürür.
- **Seri konsol** (USB-C veya J6, 115200): `durum`, `dur`, `agsifirla`, `bicimlendir evet`. Sonuncusu bütün kayıt ve ayarları siler.

## Kartsız deneme

```powershell
powershell -ExecutionPolicy Bypass -File yazilim\test\calistir.ps1 -Sanal
```

Gerçek denetim ve kayıt kodu, benzetilmiş 2S paketle çalışır. Arayüz `http://127.0.0.1:8080` adresinde açılır. Arıza denemek için adrese `/sim?ntc=0`, `/sim?vin1=0`, `/sim?tb=60`, `/sim?bat=0`, `/sim?yuk=0` veya `/sim?i2c=0` yaz. `/sim?hucre=3` takılı paketi değiştirir, `/sim?hiz=60` zamanı hızlandırır.

Otomatik testler, yaklaşık 20 saniye:

```powershell
powershell -ExecutionPolicy Bypass -File yazilim\test\calistir.ps1
```

## Bilinen sınırlar

- Ölçülen kapasite yalnız J8 yük kolunun akımıdır. Deşarjda J1 veya J2'den besleme yoksa kartın kendi tüketimi de bataryadan gider ve sonuca girmez.
- Güç girişi yokken 1S paket 3,30 V'ta kesilir. BQ25798 daha altını ölçemez.
- Q8 kısa devre olursa yazılım yükü kapatamaz, yalnız uyarır. Bu yüzden BMS ve F3 şarttır.
- ESP32 deşarjda kilitlenirse yük, kart kendini yeniden başlatana kadar yaklaşık 5 saniye açık kalabilir.
- Arayüzde kullanıcı girişi yok. Aynı ağdaki herkes kartı yönetebilir; kartı ortak bir ağa bağlama.

## Dosyalar

| Yer | İçerik |
| --- | --- |
| `lib/btc/engine` | Test akışı, akım denetimi, korumalar |
| `lib/btc/bq25798` | Şarj entegresi sürücüsü |
| `lib/btc/model` | Ayarlar, paketler ve değişmez donanım sınırları |
| `lib/btc/app` | Kayıt dosyaları ve `/api` istekleri |
| `src` | ESP32-S3'e özgü bölüm: bacaklar, Wi-Fi, web sunucusu, görevler |
| `test` | Bilgisayar testleri ve sanal kart |
