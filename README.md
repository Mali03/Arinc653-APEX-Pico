# Raspberry Pi Pico 2 üzerinde ARINC 653 prensipleriyle bölütlenmiş gerçek zamanlı sistem

FreeRTOS üzerine kurulmuş küçük bir APEX katmanı ile dört uygulama bölümünü (partition) **zamanda** ve
**bellekte** birbirinden ayıran, hataları bir Health Monitor (HM) ile yakalayıp kurtaran gömülü bir sistem.
Hedef kart Raspberry Pi Pico 2'dir (RP2350, Cortex-M33). Sensör olarak MPU6050, kayıt için SD kart kullanılır.

> **Uyarı:** Bu proje bir ders projesidir. ARINC 653 prensiplerini öğretmek için yazılmıştır;
> **uçuşa elverişli değildir** ve DO-178C gibi hiçbir sertifikasyon sürecinden geçmemiştir.
> Güvenlik açısından kritik bir sistemde kullanılmamalıdır.

---

## İçindekiler

1. [Sistem özeti](#1-sistem-özeti)
2. [Donanım ve bağlantılar](#2-donanım-ve-bağlantılar)
3. [Derleme](#3-derleme)
4. [Karta yükleme](#4-karta-yükleme)
5. [Seri konsol ve komutlar](#5-seri-konsol-ve-komutlar)
6. [Hata enjeksiyonu](#6-hata-enjeksiyonu)
7. [Diğer testler (watchdog, CRC, yapılandırma)](#7-diğer-testler)
8. [Analiz araçları](#8-analiz-araçları)
9. [SD kayıt biçimi](#9-sd-kayıt-biçimi)
10. [Yapılandırma (system.json)](#10-yapılandırma-systemjson)
11. [Dizin yapısı](#11-dizin-yapısı)
12. [Ölçülen sonuçlar](#12-ölçülen-sonuçlar)
13. [Bilinen sınırlar](#13-bilinen-sınırlar)

---

## 1. Sistem özeti

| Partition | Görev | Mod | Çevre birimi |
|---|---|---|---|
| **P1_SENSOR** | MPU6050'yi 100 Hz okur, `SENSOR_SAMPLE` portuna yazar | yetkisiz | I2C1 |
| **P2_PROC** | Hareketli ortalama uygular, `PROC_DATA` ile P3'e, `SD_SAMPLE` ile P4'e gönderir | yetkisiz | yok |
| **P3_COMM** | Her örneği CSV satırı olarak UART'a yazar; çekirdek mesajlarını (`CONSOLE`) da basar | yetkisiz | UART0 |
| **P4_LOGGER** | HM olaylarını ve saniyede bir örneği SD karta yazar | ayrıcalıklı (K-04) | SPI0, SIO |

**Zaman bölütleme:** minor frame 10 ms, major frame 100 ms. Her minor frame içinde pencereler:

```
 0 ms      2 ms      4 ms      6 ms                 10 ms
 |---P1----|---P2----|---P3----|--------P4----------|
```

Pencere sınırlarını donanım zamanlayıcısının (TIMER1) alarm kesmesi belirler. Penceresini aşan
partition `TIME_OVERRUN` olarak HM'ye bildirilir.

**Bellek bölütleme:** her partition'ın kendi RAM bölgesi vardır. P1–P3 yetkisiz modda çalışır ve MPU
(PMSAv8) yalnızca kendi bölgelerine ve kendi çevre birimlerine erişime izin verir. Başka bir bölgeye
erişim MemManage hatası üretir ve HM'ye `MEM_VIOLATION` olarak bildirilir. Stack'in altında 128 baytlık
bir koruma bandı ve PSPLIM sınırı vardır; stack taşması da `MEM_VIOLATION` olarak yakalanır.

**Partition'lar arası iletişim** yalnızca APEX portlarıyla olur (sampling ve queuing). Port tamponları
çekirdek belleğindedir, kopyalamayı SVC işleyicisi yapar ve yetkiyi çağıranın kimliğiyle denetler.

**Health Monitor:** olay → eylem tablosu `system.json`'dan gelir:

| Olay | Eylem |
|---|---|
| `MEM_VIOLATION` | `RESTART`: partition kendi bir sonraki penceresinin başında sıfırdan kurulur |
| `TIME_OVERRUN` | `LOG` |
| `PORT_UNAUTH` | `LOG` |
| `I2C_ERROR`, `SD_MISSING`, `SENSOR_MISSING` | `LOG` |

- 10 major frame içinde **3.** yeniden başlatma isteği gelen partition **DEVRE DIŞI** bırakılır (FR-4.6.7).
- Watchdog 200 ms'ye kurulur ve her major frame'de beslenir. Çekirdek kilitlenirse kart yeniden başlar.
- Kurtarılamaz bir hatada sistem **güvenli duruma** geçer: tüm partition'lar durur, UART'a
  `[FATAL] Guvenli durum: kod=N (...)` satırı yazılır.

---

## 2. Donanım ve bağlantılar

- Raspberry Pi Pico 2 (RP2350)
- MPU6050 modülü (GY-521)
- SPI SD kart modülü ve FAT32 biçimli bir microSD kart
- UART için USB-seri dönüştürücü (veya Raspberry Pi Debug Probe / Picoprobe'un UART ucu)
- Yükleme ve hata ayıklama için SWD probu (Debug Probe / Picoprobe). İsteğe bağlı; BOOTSEL ile de yüklenebilir.

| Modül | Sinyal | Pico 2 GPIO |
|---|---|---|
| UART0 (konsol) | TX → dönüştürücünün RX'i | GP0 |
| | RX ← dönüştürücünün TX'i | GP1 |
| MPU6050 (I2C1, 400 kHz) | SDA | GP26 |
| | SCL | GP27 |
| SD kart (SPI0) | MISO | GP16 |
| | CS | GP17 |
| | SCK | GP18 |
| | MOSI | GP19 |

Tüm modüller 3V3 ve GND'ye bağlanır. UART ayarı: **115200 baud, 8N1**. Pin şeması için
`docs/Pico2 Pinout.png`, prob bağlantısı için `docs/Picoprobe Connection.png` dosyalarına bakın.

---

## 3. Derleme

Gerekenler: Pico SDK **2.3.1**, ARM GCC **15_2_Rel1**, CMake, Ninja ve Python 3. En kolay yol VS Code'un
**Raspberry Pi Pico** eklentisidir; bunların hepsini `~/.pico-sdk` altına kendisi kurar.

İlk klonlamadan sonra alt modülleri indirin (FreeRTOS çekirdeği alt modüldür):

```sh
git submodule update --init --recursive
```

### Test derlemesi (varsayılan, hata enjeksiyonu açık)

VS Code'da `src` klasörünü açıp eklentinin **Compile** düğmesine basmak yeterlidir. Komut satırından:

```sh
cd src
cmake -S . -B build -G Ninja
cmake --build build
```

Çıktı: `src/build/src.elf` ve `src/build/src.uf2`.

### Üretim derlemesi (hata enjeksiyonu kapalı)

```sh
cd src
cmake -S . -B build-prod -G Ninja -DAPEX_TEST_BUILD=OFF
cmake --build build-prod
```

Bu derlemede `inj` ve `hang` komutları yoktur; `inj` yazılırsa
`gecersiz komut: enjeksiyon yalniz test derlemesinde (APEX_TEST_BUILD)` yanıtı gelir.

### CMake seçenekleri

| Seçenek | Varsayılan | Anlamı |
|---|---|---|
| `APEX_TEST_BUILD` | `ON` | Hata enjeksiyonu (`inj`) ve watchdog testi (`hang`) komutlarını derler |
| `APEX_CORRUPT_CFG_TEST` | `OFF` | İmaja bilerek yanlış CRC yazar; açılışta güvenli duruma geçişi test etmek için |

Derleme sırasında `tools/validate_config.py`, `config/system.json` dosyasını doğrular. Hata varsa
derleme durur (bkz. [Bölüm 10](#10-yapılandırma-systemjson)). Kendi kaynak dosyalarımız
`-Wall -Wextra -Werror` ile derlenir; tek bir uyarı bile derlemeyi durdurur.

---

## 4. Karta yükleme

**BOOTSEL ile (prob gerekmez):** Pico'nun BOOTSEL düğmesine basılı tutarak USB'ye takın. Bilgisayarda
`RP2350` adlı bir sürücü belirir; `src/build/src.uf2` dosyasını oraya kopyalayın. Kart kendiliğinden
yeniden başlar.

**VS Code eklentisi ile:** **Run** (picotool, BOOTSEL modunda) ya da **Flash** (SWD probu ile) düğmesi.

**OpenOCD ile (SWD probu):**

```sh
OCD=~/.pico-sdk/openocd/0.12.0+dev
"$OCD/openocd" -s "$OCD/scripts" -f interface/cmsis-dap.cfg -f target/rp2350.cfg \
  -c "adapter speed 5000" \
  -c "init; halt; mww 0x400d8000 0" \
  -c "program src/build/src.elf verify reset exit"
```

`mww 0x400d8000 0` komutu yüklemeden önce watchdog'u kapatır. Bunu yapmazsanız, çalışan sistemin
watchdog'u yükleme sırasında kartı resetleyebilir ve sonraki açılışta yanlışlıkla
"Onceki reset: watchdog" mesajı görülebilir.

---

## 5. Seri konsol ve komutlar

Herhangi bir seri terminal kullanılabilir (PuTTY, Tera Term, VS Code Serial Monitor, `python -m serial.tools.miniterm`).
Port: dönüştürücünün COM portu (ör. `COM4`), **115200 8N1**. Komutlar **Enter** (CR veya LF) ile gönderilir.

### Normal açılış çıktısı

```
[    2000] Sistem baslatiliyor
[    2000] Yapilandirma dogrulandi: 4 partition, major frame 100 ms, minor frame 10 ms, CRC=0xEEC781A4
[    2012] FreeRTOS baslatiliyor
[    2112] [P1] MPU6050 hazir (kod=0)
[    2240] [P4] SD log hazir, boot=43
[    2240] Zaman tablosu basliyor: 40 olay / 100 ms major frame
[    2249] -0.002,0.005,1.052,-1.2,2.4,-0.4
[    2259] -0.002,0.003,1.049,-1.3,2.3,-0.2
...
```

Köşeli parantez içindeki sayı açılıştan beri geçen milisaniyedir. CSV satırları P3'ten gelir ve 10 ms'de
bir basılır: `ax,ay,az` (g) ve `gx,gy,gz` (°/s), hareketli ortalamadan geçmiş değerler. Arada 10 saniyede
bir şu durum satırı görülür:

```
durum: major=98, hm_olay=0, uart_atilan=0, klog_atilan=0
```

### Komutlar

| Komut | Derleme | Ne yapar |
|---|---|---|
| `timing` | hepsi | Zaman bölütleme raporu: pencere sayısı, başlangıç sapması (jitter), süre aşımları, geçiş süresi |
| `health` | hepsi | HM raporu: olay sayıları, SD'ye yazılan HM kaydı, her partition'ın durumu, ihlal ve yeniden başlatma sayısı |
| `ports` | hepsi | APEX port raporu |
| `inj <1-6> <P1-P4>` | yalnız test | Hata enjeksiyonu (bkz. [Bölüm 6](#6-hata-enjeksiyonu)) |
| `hang` | yalnız test | Çekirdeği kilitler; watchdog testi (bkz. [Bölüm 7](#7-diğer-testler)) |

Bilinmeyen bir komutta geçerli komutların listesiyle birlikte `gecersiz komut: '...'` yanıtı gelir.

**`timing` örneği** (1041 major frame, yaklaşık 104 s çalıştıktan sonra):

```
---- timing: major=1041, minor 10 ms / major 100 ms ----
part  periyot  pencere   ort_us  max_us  >100us  asim
P1    10 ms      10414       18      91      0     0
P2    10 ms      10414       21      35      0     0
P3    10 ms      10413       21      32      0     0
P4   100 ms      10413       21      36      0     0
gecis_max=79 us, kesme_gecikme_max=12 us, kacirilan_alarm=0, sapma>100us toplam=0
```

- `ort_us` / `max_us`: pencerenin planlanan başlangıcından sapma (jitter). Hedef ≤ 100 µs.
- `asim`: penceresini aşan periyot sayısı. `gecis_max`: partition geçiş süresinin en büyüğü.

**`health` örneği** (120 enjeksiyondan sonra):

```
---- health: olay=122, kayip=0, hm_log_atilan=0 ----
uart_atilan=0, klog_atilan=0, sd_hm_kaydi=122
yeniden baslatma: olay->kurulum max=10007 us, kurma isi max=177 us
P1 P1_SENSOR  WAITING   yetkisiz    ihlal=26 son=0x20060080 yb=26
P2 P2_PROC    WAITING   yetkisiz    ihlal=26 son=0x20064080 yb=26
P3 P3_COMM    WAITING   yetkisiz    ihlal=23 son=0x20068080 yb=23
P4 P4_LOGGER  WAITING   ayricalikli ihlal=5 son=0x2006C080 yb=5
```

- `olay`: HM'ye gelen toplam olay, `kayip`: HM kuyruğu dolduğu için kaybolan olay.
- `sd_hm_kaydi`: SD'ye ERROR olarak yazılan HM kaydı sayısı. `olay` ile eşit olmalıdır.
- `ihlal`: MPU ihlali sayısı, `son`: son ihlalin adresi, `yb`: yeniden başlatma sayısı.
- Durumlar: `RUNNING`, `WAITING`, `PREEMPTED`, `STOPPED`, `DISABLED` (devre dışı).

---

## 6. Hata enjeksiyonu

Hata enjeksiyonu yalnızca **test derlemesinde** (`APEX_TEST_BUILD=ON`, varsayılan) vardır. Enjeksiyon
gerçek bir hatadır: kod hedef partition'ın kendi bağlamında, **yetkisiz modda** çalışır ve gerçekten
yasak bir işlem yapar. Yakalamak çekirdeğin, MPU'nun ve HM'nin işidir; ortada sahte bir "hata bildir"
çağrısı yoktur.

### Komut

```
inj <tur> <partition>
```

Örnekler: `inj 1 P2`, `inj 4 P3`, `inj 5 P4` (`P` harfi isteğe bağlıdır: `inj 1 2` de olur).

### Hata türleri

| Tür | Ad | Ne yapar | Beklenen HM olayı | Eylem | Hedef |
|---|---|---|---|---|---|
| **1** | `MEM_WRITE_KERNEL` | Çekirdek RAM'ine (yapılandırma tablosu) yazar | `MEM_VIOLATION` | RESTART | P1–P3 |
| **2** | `MEM_READ_OTHER` | Bir sonraki partition'ın RAM bölgesini okur (P2 → P3'ün bölgesi) | `MEM_VIOLATION` | RESTART | P1–P3 |
| **3** | `EXEC_XN` | Çalıştırılamaz (XN) olan kendi stack'inden kod çalıştırır | `MEM_VIOLATION` | RESTART | P1–P3 |
| **4** | `STACK_OVERFLOW` | Sonsuz özyinelemeyle stack'i tüketir (PSPLIM / koruma bandı) | `MEM_VIOLATION` | RESTART | P1–P4 |
| **5** | `TIME_OVERRUN` | Kendi periyodunun 3 katı boyunca meşgul döngüde kalır | `TIME_OVERRUN` | LOG | P1–P4 |
| **6** | `PORT_UNAUTH` | Yalnız çekirdeğin yazabildiği `HM_LOG` portuna mesaj gönderir | `PORT_UNAUTH` | LOG | P1–P4 |

Tür 1–3 ayrıcalıklı **P4'e uygulanamaz**: P4 MPU ile kısıtlanmaz (K-04). Denerseniz şu yanıt gelir:
`gecersiz komut: ayricalikli partition MPU ile kisitlanmaz (K-04), bu tur uygulanamaz`.

### Elle bir enjeksiyon yapmak

1. Test derlemesini karta yükleyin ve seri terminali açın (bkz. Bölüm 4 ve 5).
2. Açılış mesajlarının ve CSV satırlarının geldiğini görün.
3. Komutu yazıp Enter'a basın, örneğin `inj 1 P2`.
4. Çıktıyı okuyun:

```
[    4073] [INJ] #2 MEM_WRITE_KERNEL -> P2
[    4093] [HM] P2 yeniden baslatildi (#1, olaydan 9975 us sonra)
[    4093] [HM] P2 MEM_VIOLATION -> RESTART (detay=0x200027AC, inj=#2)
```

- `[INJ] #2`: komut kabul edildi, bu enjeksiyonun **sıra numarası** 2. Enjeksiyon, hedef partition bir
  sonraki periyodunda `apex_periodic_wait()` çağrısından döndüğünde çalışır.
- `[HM] P2 MEM_VIOLATION -> RESTART (... inj=#2)`: HM olayı yakaladı. `inj=#2` olayı hangi
  enjeksiyonun ürettiğini gösterir; sıra numarasının `[INJ]` satırındakiyle **aynı** olması gerekir.
  `inj=#0` ise olay bir enjeksiyondan gelmemiştir (ör. gerçek bir SD gecikmesi).
- `detay`: türe göre değişir. Bellek hatalarında ihlal adresi (MMFAR), stack taşmasında stack sınırı,
  süre aşımında periyot sonundan itibaren geçen µs, port hatasında port numarası.
- `yeniden baslatildi (#1, olaydan 9975 us sonra)`: partition'ın kaçıncı kez yeniden kurulduğu ve
  olaydan ne kadar sonra kurulduğu. Yeniden kurma, partition'ın **kendi** bir sonraki penceresinin
  başında yapılır. Bu yüzden diğer partition'ların pencereleri etkilenmez.
- Satırların sırası birkaç milisaniye farkla değişebilir: HM olayı ve yeniden kurulum mesajı farklı
  görevlerden yazılır.

Diğer türlerin örnek çıktıları:

```
[INJ] #30 MEM_READ_OTHER -> P2
[HM] P2 MEM_VIOLATION -> RESTART (detay=0x20068000, inj=#30)     <- P3 bölgesinin başlangıcı
[INJ] #58 EXEC_XN -> P2
[HM] P2 MEM_VIOLATION -> RESTART (detay=0x20065EE0, inj=#58)     <- stack üzerindeki kod adresi
[INJ] #80 STACK_OVERFLOW -> P2
[HM] P2 MEM_VIOLATION -> RESTART (detay=0x20064080, inj=#80)     <- stack sınırı (PSPLIM)
[INJ] #95 TIME_OVERRUN -> P2
[HM] P2 TIME_OVERRUN -> LOG (detay=0x00008ED4, inj=#95)
[INJ] #110 PORT_UNAUTH -> P2
[HM] P2 PORT_UNAUTH -> LOG (detay=0x00000003, inj=#110)          <- HM_LOG port numarası
```

5. Sonucu doğrulayın:
   - `health` komutu: ilgili partition'ın `ihlal` ve `yb` sayısı artmış, durumu `DISABLED` değil olmalı;
     `sd_hm_kaydi`, `olay` ile eşit olmalı.
   - `timing` komutu: diğer partition'larda `>100us` ve `asim` sütunları 0 kalmalı. Süre aşımı
     enjeksiyonu (tür 5) yalnızca hedef partition'ın `asim` sayısını artırır.
   - CSV satırları kesintisiz devam etmeli (P1 ya da P3 yeniden kurulurken en fazla birkaç örnek eksilir).

### Dikkat edilecekler

- **Aynı partition'a art arda hızlı enjeksiyon yapmayın.** 10 major frame (1 saniye) içinde aynı
  partition'a 3 tane RESTART eylemli hata gelirse partition kasıtlı olarak devre dışı bırakılır
  (FR-4.6.7) ve şu mesaj görülür:
  `[HM] P2 10 major frame icinde 3. yeniden baslatma istegi: DEVRE DISI (FR-4.6.7)`.
  Bunu test etmek istiyorsanız tam olarak böyle yapın: aynı satırı bir saniye içinde 3 kez gönderin.
  Devre dışı kalan partition kart yeniden başlatılana kadar çalışmaz.
- Önceki enjeksiyon henüz çalışmadan aynı partition'a yenisi gönderilirse
  `gecersiz komut: bu partition icin bekleyen enjeksiyon var` yanıtı gelir. Birkaç yüz ms bekleyin.
- Bir partition'a tür 5 (süre aşımı) uygulandığında o partition 3 periyot boyunca veri üretmez; P1'e
  uygulanırsa CSV akışında kısa bir boşluk normaldir.

### Otomatik kampanya (her türden 20 enjeksiyon, NFR-E-06)

`tools/inject_campaign.py` toplam 120 enjeksiyonu sırayla gönderir, UART çıktısını kaydeder ve
sonucu kendisi değerlendirir. Ardışık enjeksiyonlar farklı partition'lara gider; böylece devre dışı
bırakma kuralı tetiklenmez. Python paketi olarak `pyserial` gerekir (`pip install pyserial`).

```sh
cd src
python tools/inject_campaign.py COM4 --log kampanya.txt
```

| Seçenek | Varsayılan | Anlamı |
|---|---|---|
| `--per-type` | 20 | Her türden kaç enjeksiyon |
| `--gap` | 0.35 | Enjeksiyonlar arası bekleme (s) |
| `--boot-wait` | 3.0 | Başlamadan önce bekleme (s); kartı yeni resetlediyseniz açılışın bitmesi için |
| `--log` | — | Ham UART çıktısının yazılacağı dosya |

Seri terminal açıksa kapatın; port aynı anda yalnızca bir program tarafından açılabilir. Kampanya
yaklaşık 50 saniye sürer. Betik şunları denetler:

1. Her enjeksiyon konsol tarafından kabul edildi ve **aynı sıra numarasıyla** beklenen HM olayı geldi.
2. RESTART eylemli her olay için partition gerçekten yeniden kuruldu.
3. Hiçbir partition `DISABLED` ya da `STOPPED` durumda değil.
4. HM'deki toplam olay sayısı SD'ye yazılan HM kaydı sayısıyla aynı, kayıp yok (B5).
5. Kaçırılan alarm ve sapması 100 µs'yi aşan pencere yok; çıktıda `DEVRE DISI`, `gecersiz komut` ve
   `FATAL` geçmiyor.

Örnek sonuç:

```
Tur                       gonderilen  yakalanan
1 cekirdek RAM yazma              20         20
2 baska partition okuma           20         20
3 XN calistirma                   20         20
4 stack tasmasi                   20         20
5 sure asimi                      20         20
6 yetkisiz port                   20         20

Partition  RESTART-eylemi  yeniden-kurulum  durum      ihlal
P1                     26               26  WAITING       26
P2                     26               26  WAITING       26
P3                     23               23  WAITING       23
P4                      5                5  WAITING        5

HM olay=122, kayip=0, hm_log_atilan=0, SD'ye yazilan=122

SONUC: GECTI
```

Çıkış kodu 0 ise tüm kriterler sağlanmıştır, 1 ise sağlanmamıştır. Kampanyadan sonra SD kartı
bilgisayara takıp aynı koşunun UART kaydıyla karşılaştırabilirsiniz (bkz. [Bölüm 8](#8-analiz-araçları)).

---

## 7. Diğer testler

### Watchdog testi (NFR-E-03), yalnız test derlemesi

Konsola `hang` yazın. Çekirdek kesmeleri kapatıp sonsuz döngüye girer, watchdog 200 ms sonra kartı
resetler. Yeniden açılışta şu satır görülür:

```
[TEST] cekirdek kilitleniyor (kesmeler kapali)
...
[    2000] Sistem baslatiliyor
[    ....] Onceki reset: watchdog zaman asimi (zamanlayici kilitlendi)
```

Hata ayıklayıcı (debugger) kartı durdurduğunda watchdog da durur; bu yüzden adım adım hata ayıklama
sırasında reset olmaz.

### Yapılandırma CRC testi (FR-4.1.11–12)

```sh
cd src
cmake -S . -B build-crc -G Ninja -DAPEX_CORRUPT_CFG_TEST=ON
cmake --build build-crc
```

Bu imaj açılışta CRC uyuşmazlığını fark eder ve güvenli duruma geçer:
`[FATAL] Guvenli durum: kod=1 (...)`. Testten sonra normal imajı geri yükleyin.

Güvenli durum kodları: `1` CRC uyuşmuyor, `2` yapılandırma biçimi bozuk, `3` sınırlar aşılmış,
`10` zamanlayıcı hatası, `11` HM hatası, `12` partition'a atfedilemeyen donanım hatası.

### Bozuk yapılandırma testi (FR-4.1.5–10)

`config/system.json` dosyasında örneğin iki pencereyi çakıştırın ya da bir partition'ın bellek
bölgesini başka bir bölgeyle üst üste getirin ve derleyin. Derleme, hatanın ne olduğunu söyleyen bir
mesajla durur. Doğrulayıcının birim testleri: `python -m unittest tools.tests.test_validate_config`
(bkz. Bölüm 8).

### Dayanıklılık testi (NFR-P-05)

En az 1000 major frame (100 s) çalıştırıp zamanlamayı ölçün:

```sh
cd src
python tools/capture_uart.py COM4 110 --out dayaniklilik.txt --cmd 105:timing
python tools/analyze_timing.py dayaniklilik.txt
```

---

## 8. Analiz araçları

Tüm betikler `src/` dizininden çalıştırılır. Hepsi başarıda 0, başarısızlıkta 1 çıkış kodu döner.

| Betik | Ne yapar |
|---|---|
| `tools/validate_config.py` | `system.json` doğrulayıcısı. Derlemede otomatik çalışır, `config_gen.c` ve CRC-32 üretir |
| `tools/capture_uart.py` | UART çıktısını belirli süre kaydeder, istenen saniyelerde komut gönderir |
| `tools/analyze_timing.py` | UART kaydından zamanlama analizi |
| `tools/analyze_log.py` | SD kayıt dosyası analizi, isteğe bağlı UART kaydıyla karşılaştırma (B5) |
| `tools/inject_campaign.py` | Otomatik hata enjeksiyonu kampanyası (Bölüm 6) |

### capture_uart.py

```sh
python tools/capture_uart.py COM4 110 --out run.txt --cmd 50:timing --cmd 105:timing --cmd 108:health
```

`110` saniye kaydeder; `--cmd <saniye>:<komut>` ile o saniyede komut gönderir (birden çok verilebilir).

### analyze_timing.py

```sh
python tools/analyze_timing.py run.txt [--min-major 1000] [--jitter-us 100] [--switch-us 100] [--allow-overruns]
```

Kayıttaki **son** `timing` raporuna bakar ve şunları denetler: major frame sayısı ≥ 1000, pencere
sapması ≤ 100 µs, geçiş süresi ≤ 100 µs, kaçırılan alarm ve süre aşımı yok, her partition her minor
frame'de çalışmış, CSV örnekleri 100 Hz ve kayıpsız, CSV satırı ≤ 80 bayt, beklenmeyen yeniden açılış
ve `FATAL` yok. Enjeksiyonlu koşularda `--allow-overruns` ile süre aşımları ve HM olayları hata sayılmaz.

### analyze_log.py

SD kartı bilgisayara takın; dosyalar `log_XXXX.csv` adıyla kökte durur. Numara her açılışta bir
artar, en büyük numara en son koşudur.

```sh
python tools/analyze_log.py D:/log_0045.csv
python tools/analyze_log.py D:/log_0042.csv --uart kampanya.txt
```

Denetlenenler: başlık satırı, her satırın 6 alanı, zamanın hiç geri gitmemesi, geçerli seviye
(`INFO`/`WARN`/`ERROR`/`FATAL`), `SAMPLE` kayıtlarının ~1 Hz olması. `--uart` verilirse UART'taki her HM
olayının SD'de bir ERROR kaydı olup olmadığına ve enjeksiyon sıra numaralarının birebir eşleşip
eşleşmediğine bakar. `--uart` ile verilen kayıt **aynı koşuya** ait olmalıdır.

### Birim testleri

```sh
cd src
python -m unittest discover -s tools/tests -v
```

38 test vardır: yapılandırma doğrulayıcısı ve analiz betikleri sentetik kayıtlarla denenir. Kart gerekmez.

---

## 9. SD kayıt biçimi

Her açılışta yeni bir dosya açılır (`log_0001.csv`, `log_0002.csv`, ...); eski dosyalar silinmez.

```
tick_us,partition,event,level,action,data
2235962,SYS,BOOT,INFO,LOG,boot=45
3147205,P2_PROC,SAMPLE,INFO,LOG,seq=91 az=1.050
3747087,P1,MEM_VIOLATION,ERROR,RESTART,t_us=3701167 detail=536881068 seq=1
```

| Alan | Anlamı |
|---|---|
| `tick_us` | Kaydın yazıldığı an (açılıştan beri µs) |
| `partition` | Kaynak (`SYS`, `P1`…`P4`, `P2_PROC`) |
| `event` | Olay adı (`BOOT`, `SAMPLE`, `MEM_VIOLATION`, `TIME_OVERRUN`, ...) |
| `level` | `INFO`, `WARN`, `ERROR`, `FATAL` |
| `action` | HM eylemi (`LOG`, `RESTART`, ...) |
| `data` | Serbest alan. HM kayıtlarında `t_us` (olay anı), `detail` (onluk tabanda detay), `seq` (enjeksiyon sıra numarası) |

HM olayları ERROR seviyesinde yazılır ve P4'ün her periyodunda (100 ms) diske işlenir (`f_sync`).
Örnekler saniyede bir INFO seviyesinde yazılır.

---

## 10. Yapılandırma (system.json)

Sistemin tüm statik yapısı `src/config/system.json` dosyasındadır: frame süreleri, partition'lar ve
bellek bölgeleri, zaman tablosu, portlar ve HM tablosu. Derlemede doğrulayıcı şunları denetler:

- pencerelerin çakışmaması ve minor frame'e sığması
- major frame'in minor frame'in tam katı olması
- bellek bölgelerinin çakışmaması ve 32 bayt hizalı olması
- en fazla 4 partition
- port kaynak/hedeflerinin geçerli olması

Başarıda `build/generated/config_gen.c` (yapılandırma tablosu ve CRC-32) ile linker betiği parçaları
üretilir. Açılışta CRC yeniden hesaplanır; uyuşmazsa sistem güvenli duruma geçer.

Örneğin süre aşımında partition'ın yeniden başlatılmasını istiyorsanız `hm_table` içindeki
`TIME_OVERRUN` eylemini `RESTART` yapıp yeniden derleyin.

---

## 11. Dizin yapısı

```
docs/                    raporlar, pin şeması, prob bağlantısı
src/
  main.c                 açılış: yapılandırma doğrulama, sürücüler, scheduler'ı başlatma
  config/                FreeRTOSConfig.h, system.json, linker betiği parçaları
  kernel/                sched.c (zaman tablosu, yeniden başlatma, watchdog), mpu.c, svc.c,
                         hm.c, ports.c, console.c, inject.c, safe_state.c, klog.c, config.c
  apex/                  apex.h (partition'ların kullandığı tek API), SVC sarmalayıcıları,
                         apex_inject.c (enjeksiyon kodu, partition bağlamında çalışır)
  partitions/            p1_sensor.c, p2_proc.c, p3_comm.c, p4_logger.c
  drivers/               mpu6050, sd_log (FatFs), uart_drv (bloklamayan UART), uart_log (açılış)
  tools/                 doğrulayıcı, analiz ve kampanya betikleri, birim testleri
  lib/                   FreeRTOS-Kernel (alt modül), no-OS-FatFS-SD-SPI-RPi-Pico
```

Partition'lar yalnızca `apex/apex.h` içindeki API'yi kullanır:

| Fonksiyon | Ne yapar |
|---|---|
| `apex_write_sampling` / `apex_read_sampling` | Sampling porta yaz / oku (son değer, tazelik denetimi) |
| `apex_send_queuing` / `apex_receive_queuing` | Queuing porta mesaj gönder / al (FIFO) |
| `apex_get_time` | Sistem zamanı (µs) |
| `apex_periodic_wait` | Bu periyodun işi bitti; bir sonraki pencereye kadar bekle |

Hata kodları: kuyruk dolu, mesaj yok, geçersiz uzunluk, yetkisiz port, geçersiz (bayat) veri.

---

## 12. Ölçülen sonuçlar

Pico 2 üzerinde, test derlemesiyle ölçülmüştür:

| Ölçüm | Sonuç | Hedef |
|---|---|---|
| Pencere başlangıç sapması (1041 major frame) | max 91 µs | ≤ 100 µs |
| Partition geçiş süresi | max 79 µs | ≤ 100 µs |
| Süre aşımı / kaçırılan alarm (dayanıklılık) | 0 / 0 | 0 |
| CSV örnekleri | 100 Hz, 11009 örnekte kayıp yok | 100 Hz |
| Hata enjeksiyonu (6 tür × 20) | 120/120 yakalandı, sıra numaraları eşleşti | 120/120 |
| HM olayı → SD kaydı | 122/122 | hepsi |
| Olaydan yeniden kuruluma | ~10 ms (1 minor frame) | ≤ 1 major frame |
| Yeniden kurma işi | max 177 µs | — |
| SD örnek kaydı (49 dk) | 2934 kayıt, 1.00 Hz, zaman geri gitmiyor | 1 Hz |

---

## 13. Bilinen sınırlar

- **P4 ayrıcalıklı çalışır (K-04).** FatFs/SD sürücüsü DMA, SDK semaforları ve FreeRTOS olay grupları
  kullandığı için P4 MPU ile kısıtlanamaz. Bu yüzden bellek enjeksiyonları (tür 1–3) P4'e uygulanmaz.
- **Partition init kodu ayrıcalıklı çalışır.** Sürücü başlatma (I2C, SD bağlama) açılışta ve yeniden
  başlatmada ayrıcalıklı yapılır, ardından partition yetkisiz moda geçer.
- **Ara sıra P4 süre aşımı.** SD kartın yazma gecikmesi zaman zaman P4'ün 4 ms'lik penceresini aşar
  (49 dakikada 11 kez). Eylem `LOG` olduğu için sistem etkilenmez; diğer partition'lar bundan etkilenmez.
- **Tek çekirdek.** RP2350'nin yalnızca 0. çekirdeği kullanılır.
- **Simülasyon yoktur.** Tüm doğrulama gerçek kart üzerinde yapılmıştır.
- Kullanılan MPU6050 modülü bir klondur ve `WHO_AM_I` değeri 0x68 yerine 0x70 döner. Sürücü yalnızca
  0x70'i kabul eder (`drivers/mpu6050.h`, `MPU6050_WHO_AM_I_VALUE`). Orijinal bir MPU6050 takılırsa bu
  değeri 0x68 yapın, yoksa açılışta `[P1] MPU6050 baslatilamadi` görülür.
