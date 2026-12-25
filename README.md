**Türkçe** | [English](README.en.md)

# Batarya Şarj ve Kapasite Analiz Sistemi

1S–4S Li-ion ve LiPo batarya paketlerini şarj etmek, kontrollü deşarjla kapasitelerini ölçmek ve test verilerini kablosuz izlemek için geliştirdiğim tek kartlı test cihazı.

**Durum:** Şematik, dört katmanlı PCB ve üretim dosyaları hazır. Kartın dizgisi henüz yapılmadı. Gömülü yazılım ve web arayüzü yalnızca benzetim ortamında denendi; gerçek kart üzerinde ölçüm sonucu yoktur.

Proje, “Kablosuz İzlenebilir Buck-Boost Tabanlı Batarya Şarj ve Kapasite Test Sisteminin Geliştirilmesi” başlıklı TÜBİTAK 2209-A 2026 başvurumun konusudur.

![Batarya test kartının 3D render'ı](gorseller/kart_3d.png)

*3D render: KiCad tasarımından Blender ile üretildi, dizilmiş kartın fotoğrafı değildir. Bazı parçalar benzer 3D modellerle gösterilmiştir.*

## Temel Bilgiler

| Başlık | Bilgi |
|---|---|
| Desteklenen batarya | 1S–4S Li-ion / LiPo, BMS'li paket |
| Şarj katı | BQ25798 buck-boost şarj entegresi, I²C kontrol |
| Kontrol ve haberleşme | ESP32-S3-WROOM-1 N16R8, Wi-Fi |
| Kapasite ölçümü | PWM kontrollü deşarj, 0,1 Ω şönt direnç, haricî direnç yükü |
| Sıcaklık ölçümü | 10 kΩ haricî NTC |
| PCB | 4 katman, 89,3 × 76,3 mm, 106 parça, 94 bağlantı ağı |
| Tasarım aracı | KiCad 10 |

## Sistem Mimarisi

![Batarya şarj ve kapasite analiz sisteminin blok diyagramı](gorseller/blok_diyagrami.png)

- **Giriş:** Kart iki ayrı güç girişinden beslenebilir. Her girişte sigorta ve arka arkaya bağlı MOSFET çifti bulunur; BQ25798 uygun girişi seçer.
- **Şarj:** Buck-boost yapı, giriş gerilimi batarya geriliminin altında veya üstünde olsa da paketi şarj edebilir.
- **Deşarj:** Batarya, PWM ile sürülen bir MOSFET üzerinden haricî direnç yüküne boşaltılır. mAh ve Wh değerleri akımın ve gücün zamana göre toplanmasıyla hesaplanır.
- **İzleme:** ESP32-S3 kendi Wi-Fi ağını kurar ve web arayüzünü internet gerektirmeden sunar.

## Bağlantılar

| Konnektör | İşlev |
|---|---|
| J1, J2 | Güç girişleri |
| J3 | Batarya paketi |
| J4 | Haricî 10 kΩ NTC |
| J5 | USB-C: programlama ve haberleşme |
| J6 | UART hata ayıklama |
| J7 | 12 V fan |
| J8 | Haricî deşarj yükü |

| Sinyal | ESP32-S3 GPIO |
|---|---:|
| I²C SCL / SDA | 8 / 9 |
| BQ25798 INT / STAT | 10 / 11 |
| Şarj izni (CHG_EN) | 12 |
| Deşarj PWM | 4 |
| Fan | 5 |
| Deşarj akımı (ADC) | 1 |

## Donanım Tasarımı

| Şarj katı (3D render) | USB-C ve ESP32-S3 (3D render) |
|---|---|
| ![BQ25798 şarj katının yakın plan 3D render'ı](gorseller/kart_3d_sarj_kati.jpg) | ![USB-C konnektörü ve ESP32-S3 modülünün yakın plan 3D render'ı](gorseller/kart_3d_usb_esp32.jpg) |

![BQ25798 şarj katının şematiği](gorseller/sematik_sarj_kati.png)

Tüm sayfalar: [şematik PDF](donanim/Batarya_Test_Cihazi_RevC_Sematik.pdf)

| Denetim (KiCad 10.0.4) | Sonuç |
|---|---|
| ERC | 0 hata, 4 uyarı |
| DRC | 0 hata, 0 açık bağlantı |

DRC'de yazı boyutu ve ipek baskı uyarıları vardır. Ayrıca kart üzerinde 10 parçanın referansı işlev adıyla (IN1, PACK, USB-C gibi) değiştirildiği için şematik karşılaştırması uyarı verir.

## Gömülü Yazılım ve Web Arayüzü

![Web arayüzünün benzetim ekranı](gorseller/web_arayuzu_benzetim.png)

*Görüntü benzetimden alınmıştır; değerler gerçek ölçüm değildir.*

- Şarj, dinlenme ve deşarj adımlarından oluşan test programı
- Canlı gerilim, akım, güç, sıcaklık, mAh ve Wh izleme
- Kayıt karşılaştırma ve CSV dışa aktarma
- NTC kopması, sıcaklık, gerilim, giriş kaybı ve haberleşme hataları için durdurma koşulları

Arayüzü denemek için [arayuz/index.html](arayuz/index.html) dosyasını indirip tarayıcıda aç; kart bağlı olmadığında benzetim çalışır. Derleme, yükleme ve ilk çalıştırma adımları [yazılım sayfasında](yazilim/README.md), kart ile arayüz arasındaki protokol [PROTOKOL.md](arayuz/PROTOKOL.md) dosyasındadır.

## Doğrulama Hedefleri

Bunlar tasarım hedefidir, ölçülmüş sonuç değildir:

- Gerilim ölçümünde en fazla %2, akım ölçümünde en fazla %5 hata
- Kapasite ve enerji hesabında en fazla %5 sapma
- 60 dakikalık testte kayıtların en az %99'unun arayüze iletilmesi

## Bilinen Sınırlamalar

- Kartta hücre dengeleme ve elektronik ters kutup koruması yoktur. Yalnızca BMS'li paket ve ters takılamayan (polarize) konnektör kullanılmalıdır.
- Hücre sayısı otomatik tanınmaz, kullanıcı tarafından seçilir.
- 3,3 V besleme katı düşük giriş geriliminde sınırdadır. Yalnız USB ile veya boşalmış 1S paketle açılış kart üzerinde doğrulanmalıdır.
- 12 V fan çıkışı lineer regülatörden beslenir; 1S ve 2S paketlerde 12 V elde edilemez, 3S'te ve 4S'in düşük geriliminde ise garanti değildir.
- Kapasite hesabı yalnızca yük kolunun akımını kapsar, kartın kendi tüketimini içermez.

**Güvenlik:** Lityum bataryalar hatalı şarjda yanabilir. Tasarım gerçek kartta doğrulanmadığı için dosyalar üretime hazır bir ürün olarak değerlendirilmemelidir.

## Kişisel Katkım

Kartın şematiğini ve dört katmanlı PCB'sini KiCad'de tasarladım. Tasarım kuralı denetimlerini tamamlayıp Gerber ve malzeme listesi dosyalarını hazırladım. Sıradaki adımlarım kartın dizgisi, kademeli ilk çalıştırma ve ölçüm doğrulamasıdır.

## Depo İçeriği

| Klasör | İçerik |
|---|---|
| [donanim](donanim) | KiCad projesi ve şematik PDF |
| [uretim](uretim) | Gerber ve delik dosyaları, malzeme listesi |
| [yazilim](yazilim) | ESP32-S3 yazılımı (PlatformIO) ve bilgisayar testleri |
| [arayuz](arayuz) | Web arayüzü ve protokol belgesi |

**Danışman:** Doç. Dr. Mehmet Dal, Kocaeli Üniversitesi

[Mert Uzun - Proje Portfolyosu](https://github.com/mertuzun41/Projeler) | [LinkedIn](https://www.linkedin.com/in/mertuzun41/)
