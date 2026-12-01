<div align="center">

# LumanovOS

**Sıfırdan yazılmış, yerli bir x86_64 işletim sistemi.**

Önyükleyiciden çekirdeğe, dosya sisteminden pencere sunucusuna kadar her satırı bu projede yazıldı.<br>
Üstelik gerçek **Firefox**'u da çalıştırıyor.

![Sürüm](https://img.shields.io/badge/s%C3%BCr%C3%BCm-0.9-blue)
![Mimari](https://img.shields.io/badge/mimari-x86__64-orange)
![Dil](https://img.shields.io/badge/dil-C%20%2B%20Assembly-555)
![Lisans](https://img.shields.io/badge/lisans-MIT-green)
![Katkı](https://img.shields.io/badge/katk%C4%B1lar-a%C3%A7%C4%B1k-brightgreen)

<img src="docs/ekran/masaustu.png" width="820" alt="LumanovOS masaüstü">

</div>

---

## Bu proje ne?

LumanovOS, "bir işletim sistemi nasıl çalışır?" sorusunun cevabını **yaparak** bulmak isteyenler için yazıldı. Hazır bir Linux dağıtımının üstüne tema giydirmiyoruz. Bilgisayar açıldığı andan itibaren çalışan kodun neredeyse tamamı bu depoda:

- **Önyükleyici:** BIOS (MBR) ve UEFI
- **Çekirdek:** Çok çekirdekli (SMP) zamanlayıcı, sanal bellek, sistem çağrıları
- **Dosya sistemi:** Kendi tasarımımız **LumFS** (APFS gibi kopyala-yaz, `cp` anında biter)
- **Sürücüler:** USB, SATA, NVMe, ağ kartları, ses
- **Ağ:** TCP/IP yığını ve **TLS 1.3** (HTTPS)
- **Arayüz:** macOS'tan ilham alan masaüstü (Dock, bildirimler, animasyonlar, açık/koyu tema)
- **Linux uyumluluğu:** Linux programlarını değiştirmeden çalıştıran katman ve kendi **X11 sunucumuz**. Bu sayede gerçek **Firefox ESR** çalışıyor.

Türkçe klavye (TR-Q), Türkçe arayüz ve Türkçe karakterli yazı tipleri baştan beri sistemin parçası.

## Ekran görüntüleri

| Firefox (gerçek, değiştirilmemiş) | Her dilden yazı |
|---|---|
| <img src="docs/ekran/firefox-vikipedi.png" width="420"> | <img src="docs/ekran/firefox-diller.png" width="420"> |
| **Sistem Ayarları** | **Kurulum sihirbazı (ISO'dan)** |
| <img src="docs/ekran/ayarlar.png" width="420"> | <img src="docs/ekran/kurulum.png" width="420"> |

## Hızlı başlangıç

macOS ya da Linux'ta (Windows'ta **WSL** ile):

```sh
git clone https://github.com/rglomen/LumanovOS.git
cd LumanovOS
make hazirla     # derleyiciyi (Zig 0.13) ve NASM'yi tools/ altına indirir
make linux       # Firefox + Linux kütüphaneleri (~270 MB, isteğe bağlı)
make             # build/lumanov.img
make run         # QEMU'da aç
```

Gerekenler: `python3`, `make`, çalıştırmak için **QEMU**.
- macOS: `brew install qemu` ya da `sudo port install qemu`
- Ubuntu/Debian: `sudo apt install qemu-system-x86 nasm make python3`

Açılış menüsünde **Enter**'a, giriş ekranında yine **Enter**'a bas (kullanıcı: `lumanov`, parola yok).

| Komut | Ne yapar |
|---|---|
| `make run` | QEMU penceresinde masaüstü (4 çekirdek, 2 GB, ses, ağ) |
| `make run-nogui` | Sadece terminal, seri konsol |
| `make run-uefi` | UEFI ile açılış (OVMF) |
| `make iso` | Kendi ISO'nu üret: `build/LumanovOS-0.9.iso` (BIOS + UEFI) |
| `make dist` | ISO + VirtualBox (VDI) + VMware (VMDK) + başlatıcılar tek zip'te |

> 💡 **Firefox için:** En az 2 GB RAM ve donanım hızlandırma (macOS'ta HVF, Linux'ta KVM) gerekir. `make run` ikisini de otomatik açar. Firefox'u Dock'tan ya da terminalde `firefox wikipedia.org` ile aç.

### Linux tabanı: her bilgisayarda çalışan sürüm

Gerçek bilgisayarlarda sürücü desteği için masaüstümüz **Debian 13 çekirdeği** üzerinde de çalışır. Çekirdek derlenmez: Debian'ın hazır çekirdeği (3500 sürücü modülü) ve Wi-Fi / ekran kartı / ses donanım yazılımları indirilir. Pencere sunucusu ve uygulamalar aynı kaynak koddan, Linux sistem çağrılarıyla (`system/libc/linux/`) derlenir; görüntü sunucusu bizimdir (DRM/KMS + evdev, X11/Wayland yok).

```sh
make linux       # Firefox + Linux kütüphaneleri (bir kez)
make lnx-iso     # build/LumanovOS-linux.iso: BIOS + UEFI, CD / USB bellek (dd) / VirtualBox
make run-lnx-iso # QEMU'da ISO'dan aç
make lnx && make run-lnx   # hızlı geliştirme: ISO'suz, doğrudan çekirdek + initramfs
```

- **Önyükleme:** Limine (BIOS + UEFI), ISO aynı zamanda USB'ye yazılabilir melez imaj.
- **Canlı mod → kurulum:** ISO'dan açılınca *LumanovOS Kurulum* gelir; diski 1 GB sistem (FAT32/ESP) + kalıcı veri (ext2) olarak bölümler. Kurulu sistemde `/home` ve `/etc` değişiklikleri kalıcıdır.
- **Ayarlar:** çözünürlük (monitörün EDID listesi, anında), ses (ALSA), ağ (DHCP, ping, NTP), donanım ağacı, diskler, VNC ekran paylaşımı Linux'ta çalışır.
- **Kullanıcılar (standart Linux):** `/etc/passwd`, `/etc/group`, `/etc/shadow` (SHA-512 `$6$`). Yöneticiler `sudo` grubundadır ve Terminal'de `sudo komut` kullanabilir; standart kullanıcılar sistem ayarları için bir yöneticinin parolasıyla geçici izin alır. `root` ayrı bir hesaptır ve varsayılan olarak kapalıdır (Ayarlar > Kullanıcılar'dan açılabilir, giriş ekranında *Diğer Kullanıcı*). Ses ve ekran aygıtları `audio` / `video` gruplarına açıktır; profil resmi için `~/.face`.
- **Masaüstü:** buzlu cam giriş ekranı, uygulama çekmecesi (Dock'taki ızgara simgesi ya da Alt+A), dosya yöneticisinde liste/simge görünümü, kopyala/kes/yapıştır, çoklu seçim, arama, Bilgi Al ve resim önizlemeleri.
- Ayrıntılar: [lnx/hazirla.py](lnx/hazirla.py) (paketler, depmod, initramfs, ISO), [lnx/init](lnx/init) (sürücüler, ortam, kalıcılık), [lnx/iso.py](lnx/iso.py) (ISO 9660 + Rock Ridge + El Torito).

### VirtualBox'a kurmak

1. `make dist`
2. `build/dist/LumanovOS-0.9/virtualbox-kur.sh` (Windows'ta `.bat`) sanal makineyi hazırlar ve ISO'dan başlatır.
3. Açılan **LumanovOS Kurulum** sihirbazında **Kur → disk seç → Sil ve Kur**. Bundan sonra sistem diskten açılır.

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
bootloader/   MBR + stage2 (BIOS) ve UEFI önyükleyici
Kernel/       çekirdek: bellek, zamanlayıcı, SMP, syscall, LumFS, IPC, ağ, Linux katmanı
driver/       sürücüler: ATA/AHCI/NVMe, xHCI/EHCI USB, e1000/RTL8169/virtio, HDA ses...
system/       libc, grafik (gfx), resim/video kodekleri, pencere sunucusu
app/          masaüstü uygulamaları: Dosyalar, Terminal, Ayarlar, Kurulum, X11 sunucusu...
systemapp/    kabuk ve komutlar: sh, ls, cp, ps, ping, http...
rootfs/       sistem diskine giren dosyalar (/etc, /home, yazı tipleri)
tools/        disk/ISO/yazı tipi üreticileri, indirme betikleri
docs/         teknik belge (TEKNIK.md) ve ekran görüntüleri
arsiv/        emekliye ayrılmış bileşenler (eski yerli tarayıcı)
ARK/          sistemi yönetecek yapay zekâ ajanının tasarımı
```

Ayrıntılı mimari, disk düzeni ve tüm özellikler: **[docs/TEKNIK.md](docs/TEKNIK.md)**

## Neler çalışıyor?

- ✅ BIOS ve UEFI açılış, canlı ISO, diske kurulum sihirbazı
- ✅ Çok çekirdek (SMP), kesintili çoklu görev, çok kullanıcı + izinler
- ✅ LumFS: kopyala-yaz klonlama, çöp kutusu
- ✅ USB 3/2 (klavye, fare, tablet, bellek, Bluetooth tarama), SATA, NVMe, IDE (DMA)
- ✅ TCP/IP, DHCP, DNS, TLS 1.3 + X.509 sertifika doğrulama, VNC ekran paylaşımı
- ✅ JPEG / PNG / WebP / SVG / GIF / MP4 görüntüleme, ses (HD Audio, AC'97)
- ✅ Linux uygulamaları: musl, pthread, epoll, Unix soketleri, X11 (MIT-SHM)
- ✅ Gerçek Firefox ESR 115: HTTPS, JIT, sekmeler, CJK/Arapça/Hint yazıları

## Yol haritası: yardıma ihtiyacımız var!

İşletim sistemi geliştirmek göründüğü kadar korkutucu değil. Aşağıdaki işlerin çoğu tek bir dosyada başlayıp bitiyor:

| Zorluk | İş |
|---|---|
| 🟢 Kolay | Yeni uygulamalar: saat/alarm, takvim, hava durumu (HTTPS hazır), oyunlar (mayın tarlası, 2048) |
| 🟢 Kolay | Kabuk komutları: `head`, `tail`, `wc`, `find`, `tree`, `sort` |
| 🟡 Orta | Gerçek donanım raporu aracı: hangi aygıt tanındı, hangisi değil |
| 🟡 Orta | Ayarlar'a dil seçeneği, klavye düzenleri (TR-F, US) |
| 🟡 Orta | Yeni ağ kartı sürücüleri (Intel I219/I225, Realtek RTL8125) |
| 🔴 Zor | ACPICA entegrasyonu (gerçek bilgisayarlarda kesme yönlendirme, güç yönetimi) |
| 🔴 Zor | Wi-Fi, ekran kartı hızlandırma, ses kaydı |
| 🔴 Zor | **ARK**: sistemi gözetleyen yapay zekâ ajanı (bkz. `ARK/README.md`) |

Gerçek bilgisayarlarda donanım desteği en büyük eksiğimiz. Çekirdeği Linux tabanına taşımak da masadaki seçeneklerden biri; fikrin varsa bir *issue* aç.

## Katkıda bulun

Her seviyeden katkıya açığız; ilk katkın bir yazım hatası düzeltmesi bile olabilir. Nasıl başlayacağın, kod kuralları ve test yöntemi **[KATKI.md](KATKI.md)** dosyasında.

1. Depoyu *fork*'la, bir dal aç (`git checkout -b saat-uygulamasi`)
2. Değişikliğini QEMU'da dene (`make run`)
3. *Pull request* gönder. Ekran görüntüsü eklersen çok seviniriz.

Sorun mu buldun? **Issues** sekmesinden yaz. Hangi bilgisayarda/sanal makinede ne olduğunu ve varsa seri konsol çıktısını eklemen yeterli.

## Lisans

LumanovOS kaynak kodu **[MIT lisansı](LICENSE)** ile dağıtılır: kullan, değiştir, paylaş.
`make linux` ile indirilen Firefox ve Linux kütüphaneleri ile yazı tipleri kendi lisanslarıyla gelir (Firefox: MPL-2.0; yazı tipleri: `rootfs/usr/share/fonts/LISANS.txt`).

<div align="center">

**Bir yıldız ⭐ bırakırsan daha çok kişiye ulaşırız.**

</div>
