<div align="center">

# LumanovOS

**Debian 13 üzerinde, kendi masaüstü, görüntü sunucusu ve uygulamalarıyla yerli bir işletim sistemi.**

Çekirdek, sürücüler ve paketler Debian'dan gelir: `apt install` ile binlerce uygulama kurulur;<br>
ekrana çizilen her piksel, pencere sunucusu, X11 sunucusu, uygulamalar ve kurulum bu projede yazıldı.

![Sürüm](https://img.shields.io/badge/s%C3%BCr%C3%BCm-0.10-blue)
![Mimari](https://img.shields.io/badge/mimari-x86__64-orange)
![Çekirdek](https://img.shields.io/badge/%C3%A7ekirdek-Linux%206.12-555)
![Lisans](https://img.shields.io/badge/lisans-MIT-green)
![Katkı](https://img.shields.io/badge/katk%C4%B1lar-a%C3%A7%C4%B1k-brightgreen)

<img src="docs/ekran/giris.png" width="820" alt="LumanovOS giriş ekranı">

</div>

---

## Bu proje ne?

LumanovOS, macOS'tan ilham alan, Türkçe öncelikli bir masaüstü işletim sistemi. Hazır bir masaüstü ortamına (GNOME, KDE) tema giydirmiyoruz:
Linux çekirdeğinin üstünde çalışan her şey bizim:

- **Görüntü sunucusu:** kendi pencere sunucumuz (DRM/KMS + evdev) ve Linux uygulamaları için kendi X11 sunucumuz. Xorg, Wayland, GNOME, KDE yok.
- **Debian 13 tabanı:** `apt`, `dpkg`, glibc. **Brave** ve **VSCodium** (VS Code'un açık kaynak derlemesi) hazır gelir; `sudo apt install gimp` ile kurulan uygulama simgesiyle uygulama çekmecesine düşer. Kurulu sistemde kurulanlar kalıcıdır.
- **Masaüstü:** Dock, uygulama çekmecesi, bildirimler, widget'lar, animasyonlar, açık/koyu tema, buzlu cam giriş ekranı, açılış ve kapanış animasyonu.
- **Uygulamalar:** Dosyalar, Sistem Ayarları, Terminal (bash, gerçek uç birim), Not Defteri, Resimler, Videolar, Sistem İzleyici, Hesap Makinesi.
- **Sistem:** kendi C kütüphanemiz, kurulum sihirbazı (dil, bölge, disk, kullanıcı), standart Linux kullanıcı modeli (`sudo`, root ayrı), Wi-Fi, ses, ağ.
- **Diller:** kaynak dil Türkçe; yeni dil eklemek için bir çeviri dosyası yeterli ([docs/DIL.md](docs/DIL.md)). İngilizce hazır.

> **Lumanov Kernel:** Projenin ilk hâli önyükleyiciden çekirdeğe kadar sıfırdan yazılmıştı. O çekirdek bu depoda `Kernel/`, `bootloader/`, `driver/` altında yaşamaya ve derlenmeye devam ediyor (`make run`), ayrıca geçmişiyle birlikte ayrı bir depoda: **[rglomen/lumanov-kernel](https://github.com/rglomen/lumanov-kernel)**. Gerçek bilgisayarlarda sürücü desteği için LumanovOS artık Linux çekirdeğini kullanıyor; masaüstü ve uygulamalar iki çekirdekte de aynı kaynak koddan derlenir.

## Ekran görüntüleri

| Brave (bizim X11 sunucumuzda) | VSCodium |
|---|---|
| <img src="docs/ekran/brave.png" width="420"> | <img src="docs/ekran/vscodium.png" width="420"> |
| **Uygulama çekmecesi (apt ile kurulan Mousepad dahil)** | **Terminal: sudo apt** |
| <img src="docs/ekran/cekmece.png" width="420"> | <img src="docs/ekran/terminal-apt.png" width="420"> |
| **Wi-Fi (Sistem Ayarları)** | **Kurulum sihirbazı** |
| <img src="docs/ekran/wifi.png" width="420"> | <img src="docs/ekran/kurulum-ozet.png" width="420"> |

## Hızlı başlangıç

**Hazır ISO:** [Sürümler (Releases)](https://github.com/rglomen/lumanovos/releases/latest) sayfasından `LumanovOS-linux.iso` dosyasını indir.

**Kendin derle:** macOS ya da Linux'ta (Windows'ta **WSL** ile):

```sh
git clone https://github.com/rglomen/lumanovos.git
cd lumanovos
make hazirla     # derleyici (Zig 0.13) ve NASM'yi tools/ altına indirir
make lnx-iso     # build/LumanovOS-linux.iso: BIOS + UEFI, CD / USB bellek / VirtualBox
make run-lnx-iso # QEMU'da aç
```

İlk `make lnx-iso` Debian çekirdeğini, donanım yazılımlarını ve [`tools/debian-paketler.txt`](tools/debian-paketler.txt) kilit dosyasındaki
285 paketi (~580 MB, Brave ve VSCodium dahil, her biri SHA-256 ile doğrulanır) indirir. Paketler senin bilgisayarında çalıştırılmaz:
QEMU'da birkaç dakikalık bir sanal makine açılır, `dpkg` ile kurar ve sonucu `lumanov.sfs` olarak yazar ([lnx/kokfs.py](lnx/kokfs.py)).
Paket listesini güncellemek için: `python3 lnx/debian.py cozumle`.
Gerekenler: `python3`, `make`, **QEMU** (derleme için de), denemek için QEMU ya da **VirtualBox**.

**VirtualBox:** Yeni sanal makine → Tür *Linux*, Sürüm *Other Linux (64-bit)*, en az 3 GB RAM (Brave / VSCodium için 4 GB), en az 8 GB disk, ekran kartı **VMSVGA**.
ISO'yu optik sürücüye tak ve başlat (BIOS ve UEFI ikisi de çalışır). Giriş ekranında **Enter**: kullanıcı `lumanov`, parola yok.
Açılan **LumanovOS Kurulum** sihirbazıyla diske kurabilirsin; kurulumdan sonra ISO'yu çıkarıp yeniden başlat.

**Gerçek bilgisayar:** ISO'yu USB belleğe yaz (Windows'ta Rufus **DD kipi**, macOS/Linux'ta `dd`). Açılmazsa Secure Boot'u kapat.

| Komut | Ne yapar |
|---|---|
| `make lnx-iso` | LumanovOS ISO'su (Linux çekirdeği) |
| `make run-lnx-iso` | ISO'yu QEMU'da aç |
| `make lnx && make run-lnx` | hızlı geliştirme: yeni initramfs (masaüstü, uygulamalar) + mevcut ISO'nun Debian sistemi |
| `make dil` | çeviri şablonunu üret, dil dosyalarını denetle |
| `make && make run` | **Lumanov Kernel** (sıfırdan yazılmış çekirdek) ile aç |

## Neler var?

- ✅ BIOS + UEFI açılış (Limine), USB'ye yazılabilir melez ISO, VirtualBox / QEMU / VMware
- ✅ Kurulum sihirbazı: dil, saat dilimi, klavye, sistem bölümü ve takas alanı, kullanıcı, otomatik giriş
- ✅ Debian 13 + `apt`: Brave, VSCodium hazır; kurulan uygulamalar çekmeceye simgesiyle gelir, kurulu sistemde kalıcıdır (ext4 veri bölümünde overlay üst katmanı)
- ✅ Linux kullanıcı modeli: `/etc/passwd`, `/etc/shadow` (SHA-512), `sudo` grubu, root varsayılan kapalı
- ✅ Ekran: monitörün gerçek çözünürlükleri, anında geçiş (DRM/KMS)
- ✅ Ağ: kablolu (DHCP, DNS, NTP), **Wi-Fi** (WPA2/WPA3, `wpa_supplicant`), VNC ekran paylaşımı
- ✅ Ses (ALSA), USB klavye/fare/bellek, SATA/NVMe, Debian donanım yazılımları
- ✅ GTK ve Electron/Chromium uygulamaları kendi X11 sunucumuzda (Brave, VSCodium, Mousepad denendi)
- ✅ Türkçe ve İngilizce arayüz, eklenebilir dil sistemi

## İlk uygulamanı yaz (5 dakika)

`app/` klasörüne bir `.c` dosyası koymak yeterli: `make` onu derleyip sisteme ekler. Örnek: [`app/sayac.c`](app/sayac.c)

```c
#include "ui.h"

static int sayi;

int main(void) {
    window_t *w = ui_open("Sayac", 300, 160);
    for (;;) {
        gfx_fill(&w->c, 0, 0, w->w, w->h, UI_BG);
        char s[16]; snprintf(s, sizeof s, "%d", sayi);
        ui_text_center(&w->c, rect_make(0, 30, w->w, 40), s, UI_TEXT);
        ui_button(&w->c, rect_make(90, 100, 120, 36), "Arttır", true);
        ui_flush(w);

        struct gui_event e;
        if (ui_event(w, &e, -1) <= 0) continue;
        if (e.type == EV_CLOSE) break;
        if (e.type == EV_MOUSE_DOWN && ui_hit(rect_make(90, 100, 120, 36), e.x, e.y)) sayi++;
    }
    return 0;
}
```

`make && make run`, sonra terminalde `sayac`. Kullanabileceğin her şey `system/libc/include/` altında: `ui.h` (pencere, düğme, metin kutusu, menü), `gfx.h` (çizim), `lum.h` (dosya, süreç, ağ), `httpc.h` (HTTPS).

<img src="docs/ekran/sayac.png" width="480" alt="Örnek uygulama">

## Proje haritası

```
system/       libc (Linux arka ucu: system/libc/linux/), grafik, kodekler, pencere sunucusu
app/          masaüstü uygulamaları: Dosyalar, Terminal, Ayarlar, Kurulum, X11 sunucusu...
systemapp/    kabuk ve komutlar: sh, sudo, ls, cp, ps, ping, açılış animasyonu...
lnx/          Linux tabanı: Debian kök sistemi (debian.py, kokfs.py), initramfs/ISO (hazirla.py), açılış (init, init2)
rootfs/       sisteme giren dosyalar (/etc, /home, yazı tipleri, dil dosyaları)
tools/        indirme betikleri, dil aracı (dil.py), disk/ISO/yazı tipi üreticileri
docs/         teknik belge (TEKNIK.md), dil sistemi (DIL.md), ekran görüntüleri
Kernel/, bootloader/, driver/   Lumanov Kernel: sıfırdan yazılmış çekirdek, önyükleyici, sürücüler
arsiv/        emekliye ayrılmış bileşenler (eski yerli tarayıcı)
ARK/          sistemi yönetecek yapay zekâ ajanının tasarımı
```

Ayrıntılı mimari: **[docs/TEKNIK.md](docs/TEKNIK.md)**

## Yol haritası: yardıma ihtiyacımız var!

| Zorluk | İş |
|---|---|
| 🟢 Kolay | Yeni uygulamalar: saat/alarm, takvim, hava durumu, oyunlar (mayın tarlası, 2048) |
| 🟢 Kolay | **Yeni dil**: `python3 tools/dil.py yeni de Deutsch` ve dosyayı doldur ([docs/DIL.md](docs/DIL.md)) |
| 🟡 Orta | Menü çubuğunda Wi-Fi / ses / pil simgeleri, kurumsal (802.1X) Wi-Fi |
| 🟡 Orta | Gerçek donanım raporları: hangi bilgisayarda ne çalıştı, ne çalışmadı (issue aç) |
| 🟡 Orta | Komut satırı araçlarının çevirisi, yaz/kış saati desteği |
| 🔴 Zor | Diskte mevcut sistemin yanına kurulum (çift açılış), Bluetooth |
| 🔴 Zor | Ekran kartı hızlandırma (Mesa), uygulama mağazası |
| 🔴 Zor | **ARK**: sistemi gözetleyen yapay zekâ ajanı (bkz. `ARK/README.md`) |

## Katkıda bulun

Her seviyeden katkıya açığız; ilk katkın bir yazım hatası düzeltmesi bile olabilir. Nasıl başlayacağın, kod kuralları ve test yöntemi **[KATKI.md](KATKI.md)** dosyasında.

1. Depoyu *fork*'la, bir dal aç (`git checkout -b saat-uygulamasi`)
2. Değişikliğini QEMU'da dene (`make run`)
3. *Pull request* gönder. Ekran görüntüsü eklersen çok seviniriz.

Sorun mu buldun? **Issues** sekmesinden yaz. Hangi bilgisayarda/sanal makinede ne olduğunu ve varsa seri konsol çıktısını eklemen yeterli.

## Lisans

LumanovOS kaynak kodu **[MIT lisansı](LICENSE)** ile dağıtılır: kullan, değiştir, paylaş.
Derlemede indirilen Debian paketleri, Brave (MPL-2.0) ve VSCodium (MIT) kendi lisanslarıyla gelir; Microsoft'un VS Code derlemesi lisansı gereği ISO'ya konmaz, isteyen `apt` ile kurabilir; Debian paketlerinin kaynak kodu [sources.debian.org](https://sources.debian.org)'dadır. Lumanov Kernel derlemesinde `make linux` ile indirilen Firefox ve yazı tipleri de kendi lisanslarıyla gelir (yazı tipleri: `rootfs/usr/share/fonts/LISANS.txt`).

<div align="center">

**Bir yıldız ⭐ bırakırsan daha çok kişiye ulaşırız.**

</div>
