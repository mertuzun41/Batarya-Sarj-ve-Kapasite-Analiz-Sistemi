# Arayüz – kart protokolü

Kart tarafı `../yazilim` klasöründedir. `index.html` tek dosyadır, internet gerektirmez. ESP32-S3 bu dosyayı kök adreste (`/`) sunar; gzip'li hâli yaklaşık 48 kB'dir (`Content-Encoding: gzip`). Dosya bilgisayardan doğrudan açılırsa veya adrese `?demo` eklenirse benzetim çalışır.

## Uç noktalar

| İstek | İçerik |
| --- | --- |
| `GET /api/state` | `{cfg, profiles, active, run, events, dev, t}`. `run` yoksa `null`; varsa `{id, t0, prog, prof, lim, step, loop}`. `lim` testin başladığı andaki sınırlardır: `{tmin, tdie, hours, imax}`. Wi-Fi parolaları her zaman boş döner. |
| `PUT /api/config` | `cfg` nesnesinin tamamı. Boş parola "değiştirme" demektir. |
| `PUT /api/profiles` | `{profiles, active}` |
| `POST /api/cmd` | `{cmd}`: `start` (+`prog`), `stop`, `pause`, `resume`, `skip`, `ack`, `time` (+`t` ms, `tz` dk), `restart`, `factory`. Uygulanamayan komut 409 ve nedenini döndürür. Saat, test sürerken değiştirilmez. |
| `GET /api/runs` | `[{id, t0, name, prof, cells, cap, wifi, mah, wh, i, dur, end}]`, yeniden eskiye. `id` metindir. `end`: `ok`, `stop`, `fault`; süren kayıt listede yer almaz. Deşarj içermeyen turda `mah`, `wh` ve `i` `null` olur. Her tur ayrı kayıttır. |
| `GET /api/runs/{id}.csv`, `GET /api/runs/live.csv` | Ham kayıt. Başlık: `n,t,st,loop,step,vb,ib,vin,iin,vs,tb,td,d,mah,wh`. Ayraç virgül, ondalık nokta, boş alan = okunamadı. |
| `DELETE /api/runs/{id}` | Kaydı siler |
| `GET /api/cal/{vb,il,ic,tb}` | `{raw, sd, n}`: düzeltme uygulanmamış, ortalaması alınmış ölçüm. Yeterli örnek yoksa 409. |
| `GET /api/regs` | `{"0A":"A3","01":"04EC",…}`: BQ25798'den geri okunan değerler, büyük harf onaltılık. Entegre enerjisizse 503. |
| `POST /api/ota` | Gövde: `.bin` dosyası. Test sürerken 409; başka bir kartın yazılımıysa 400. |
| `GET /api/events` | Server-Sent Events, aşağıda |

`Origin` başlığı `Host` ile uyuşmayan veya kartın adı ve IP adresi dışında bir adla gelen istek 403 alır.

Hata durumunda 4xx/5xx ve düz metin kısa açıklama döner; arayüz bunu gösterir. `cfg` ve `profiles` alanlarının adları ve varsayılanları `index.html` içindeki `CFG0` ve `PROF0` nesneleridir. Seçim kutularındaki sayılar doğrudan BQ25798 bit alanı kodudur.

## Olay akışı

- `event: t`: saniyede bir ölçüm. `id:` satırına sıra numarası (`n`) yazılır. Tarayıcı kopup geri gelince `Last-Event-ID` gönderir; kart aradaki kayıtları yeniden yollar. Teslim oranı bu numaradan hesaplanır.
- `event: log`: `{t, k, m}`; `k`: `info`, `warn`, `err`.
- `event: state`: gövdesi önemsiz; arayüz `/api/state` adresini yeniden okur. Tur değişiminde, test başlayıp bitince ve ayar başka tarayıcıdan değişince gönderilir. Kopup geri gelen tarayıcıya ilk olay olarak gönderilir.

`t` alanları: `n` sıra, `t` zaman (ms), `run` test kimliği (yoksa 0, her turda değişir), `st` (`idle charge discharge rest paused done fault`), `chg` (REG1C CHG_STAT, 0–7), `loop`, `step`, `el` adım süresi (sn), `tot` tur süresi (sn), `vb` batarya V, `ib` batarya A (artı şarj, eksi deşarj), `vin`, `iin`, `src` (0/1/2), `v1`, `v2` (VAC1/VAC2), `vs` SYS, `tb` NTC °C (kopuksa `null`), `td` BQ25798 °C, `d` PWM 0–1, `fan` 0/1, `mah`, `wh` (adım başında sıfırlanır), `flt` hata kodu: `ntc_open`, `over_temp`, `too_cold`, `die_temp`, `vbat_low`, `vbat_high`, `vin_lost`, `over_cur`, `load_open`, `load_stuck`, `watchdog`, `max_time`, `link_lost`, `reg_mismatch`, `no_charge`. Metinleri `index.html` içinde `FLT` nesnesindedir. `vb` 2,7 V altındaysa batarya yok sayılır: BQ25798 boş BAT ucunu yaklaşık 2,5 V'ta tutar.

## Program

`{name, loops, wifi, steps}`; `wifi`: `on`, `off`, `alt` (tek turlar açık, çift turlar kapalı). Gerilimler **hücre başınadır**.

- `{k:"charge", v, i, it}`: hedef V, akım A, bitirme akımı A
- `{k:"rest", m}`: dakika
- `{k:"discharge", mode:"cc"|"res", i, vc}`: akım A, kesme V

## Yazılımın uyması gerekenler

Arayüzdeki denetimler kolaylıktır, koruma değildir. Aşağıdakileri kart kendisi uygulamalıdır.

1. Açılışta GPIO12 (CHG_EN) ve GPIO4 (deşarj PWM) düşük kalır. Enerji kesintisinden sonra test kendiliğinden sürmez.
2. Gelen her değer kartta yeniden sınırlanır; tarayıcıdan gelen sınıra güvenilmez.
3. Test, başladığı andaki ayar ve paketin kopyasıyla çalışır. Sonradan kaydedilen ayar sonraki testte geçerlidir.
4. BQ25798 yazım sırası, CHG_EN düşükken: REG0A (CELL) → REG00, REG01, REG03 → diğerleri. CELL yazımı VSYSMIN, VREG ve ICHG'yi varsayılana döndürür; CELL aralığı dışındaki VREG yazımı yok sayılır. Hepsi geri okunur, fark varsa `reg_mismatch` hatası verilir ve şarj başlamaz.
5. U1 D+/D− boşta olduğundan REG11 `AUTO_INDET_EN` kapatılır; açık kalırsa kaynak takılınca IINDPM ayarın üzerine yazılabilir. Elle VINDPM seçiliyse REG05 her kaynak takılışında yeniden yazılır.
6. Gözetim süresi dolunca ICHG gibi alanlar varsayılana döner. `STOP_WD_CHG=1` kullanılır, `WD_RST` yalnız ölçüm ve kontrol döngüsü sağlıklıyken gönderilir.
7. NTC yoksa veya sıcaklık sınır dışındaysa ne şarj ne deşarj yapılır. `TS_IGNORE` kullanılmaz.
8. Şarj ve deşarj hiçbir zaman birlikte etkin olmaz; geçişte önce açık olan kapatılıp doğrulanır.
9. Kontrol, kayıt ve sınırlar Wi-Fi görevinden bağımsız çalışır.
10. `stop` her durumda kabul edilir ve yanıt, çıkışlar kapatıldıktan sonra verilir.

Yazmaç kodlaması için `index.html` içindeki `regs()` işlevi örnek alınabilir. Kaynak: TI SLUSDV2C, bölüm 7.3.2 ve 7.5.
