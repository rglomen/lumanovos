# LumanovOS

Sıfırdan yazılan, yerli bir x86_64 işletim sistemi. Bootloader'dan çekirdeğe, dosya sisteminden pencere sunucusuna, JavaScript motorundan TLS/X.509 yığınına kadar her parçası bize ait.

## Klasörler

| Klasör | İçerik |
|---|---|
| `bootloader/` | `stage1.asm` (MBR + bölüm tablosu) → `stage2.asm` (açılış menüsü, A20, E820, VESA grafik modu, canlı mod için sistem bölümünü RAM'e kopyalama, long mode) ve **`uefi.c`** (yerel `x86_64` PE32+ UEFI GOP önyükleyicisi, `BOOTX64.EFI`) |
| `Kernel/` | Çekirdek: GDT/TSS, IDT, istisnalar, **APIC + çok çekirdekli SMP**, PMM, **VMM**, heap, **zamanlayıcı** (250 Hz), **syscall**, **Linux `x86_64` uyumluluk katmanı** (`linux_abi.c`, `linux_ev.inc`: dinamik ELF/`ld-musl`, `pthread`/`clone`, `futex`, `epoll`/`eventfd`/`timerfd`, `AF_UNIX`), **LumFS** (CoW + izinli), **IPC** (paylaşılan bellek + mesaj kapıları), ekran/girdi aygıtı, ağ yığını, ses, acil durum kabuğu |
| `driver/` | VGA/grafik konsol, seri port, PIC, PIT, PS/2 klavye (TR-Q) ve fare, ATA (IDE) ve AHCI (SATA) disk, **USB: xHCI + EHCI (USB 2.0) + hub + HID (klavye/fare/tablet) + toplu depolama + Bluetooth HCI (`usb_bt.c`)**, **kablosuz ağ kartı tanıma (`wifi.c`)**, **NVMe**, **virtio-blk**, **ağ: Intel e1000, Realtek RTL8139/RTL8169, virtio-net**, **ses: HD Audio + AC'97**, RTC saat, VESA/BGA/UEFI GOP framebuffer, PCI, ACPI (MADT/FADT/DSDT) |
| `system/` | `include/abi.h` (kernel ile ortak sözleşme), `include/ws.h` (pencere sunucusu protokolü), `libc/` (syscall, printf, malloc, ui, **TLS 1.3 + X.509 doğrulama**, **`LumanovJS` ES5/ES6 JavaScript motoru**, HTTP/1.1 istemcisi, kullanıcı veritabanı + SHA-256, pencere sunucusu istemcisi), `gfx/` (2D grafik, kenar yumuşatmalı yazı tipi), `codec/` (**JPEG, PNG, WebP, SVG, GIF, ICO, QOI, BMP, TGA, PPM; MP4, AVI, LMV1, WAV**), **`windowserver/`** (kullanıcı alanında çalışan pencere sunucusu ve compositor) |
| `systemapp/` | Sistem programları: `giris sh ls cat cp mv rm mkdir touch stat chmod whoami grep ps kill mem df date uptime about lsdev ag ping host http indir kablosuz paylas vncsunucu ses` |
| `app/` | Masaüstü uygulamaları: `dosyalar firefox terminal notdefteri resimler videolar hesap izleyici ayarlar hakkinda xsunucu` + test: `hello spin memtest crash` |
| `arsiv/` | Sistemden çıkarılan eski bileşenler (ör. `arsiv/tarayici`: yerli HTML/CSS/JS tarayıcısı; Firefox'a geçildi) |
| `rootfs/` | Sistem diskine kopyalanan dosyalar (`/home/lumanov`, `/etc`, Kök CA sertifikaları, Linux uyumluluk kütüphaneleri `/lib`, `/usr/lib`, `/usr/bin`) |
| `ARK/` | Sistemi yönetecek yapay zeka ajanı tasarımı (bkz. `ARK/README.md`) |
| `tools/` | NASM, Zig (clang + lld), `mkfs.py` (LumFS biçimlendirici + örnek medya), `mkfont.py` (kenar yumuşatmalı glif atlası + simgeler → `rootfs/etc/sistem.luf`), `mkca.py` (Mozilla kök sertifika deposu → `rootfs/etc/sertifikalar.lca`), `mkefiboot.py` (FAT16 EFI sistem bölümü), `mkiso.py` (hibrit BIOS + UEFI canlı ISO), `mp4_to_lmv.py` |
| `dist/` | Başka makinede deneme paketi: başlatıcılar ve `OKUBENI.txt` |

## Derleme ve çalıştırma

```sh
make            # build/lumanov.img + build/efiboot.img (BIOS ve UEFI önyüklemeye hazır)
make run        # QEMU penceresi (4 çekirdek SMP, ses, ağ, xHCI tablet) + seri konsol
make run-uefi   # OVMF (EDK2) ile yerel x86_64 UEFI GOP açılışı
make run-nogui  # sadece terminal
make run-ahci   # disk SATA/AHCI denetleyicisinde (gerçek PC gibi; tüm run hedefleri 2 GB + HVF/KVM)
make run-usb    # USB bellekten açılış; PS/2 yok, klavye/fare/disk tamamen USB
make iso        # build/LumanovOS-<sürüm>.iso + surumler/ arşivi (hem BIOS hem UEFI canlı ISO)
make run-iso    # ISO'dan açılış (QEMU CD-ROM)
make dist       # build/dist/LumanovOS-<sürüm>.zip: ISO + img + VDI + VMDK + başlatıcılar
```

Gereksinim: QEMU (`sudo port install qemu` veya `brew install qemu`). Başka makinede derlemek için PATH'te `zig` (0.13+), `nasm` ve `python3` yeterli.
Kullanıcı programları değişince LumFS bölümü baştan oluşturulur; sadece kernel değişirse dosyalar korunur.

Disk düzeni: `LBA 0` MBR + bölüm tablosu, `1..32` stage2, `33..` kernel (1. bölüm, aktif), `LBA 4096..` LumFS (2. bölüm, tip `0x7F`). UEFI sistemlerde `efiboot.img` içindeki `\EFI\BOOT\BOOTX64.EFI` çekirdeği ve GOP ekranını doğrudan başlatır.

## Başka bilgisayarda çalıştırma

`make dist` ile oluşan paket QEMU, VirtualBox, VMware ve gerçek PC'de (**hem UEFI hem Legacy BIOS/CSM** açılışıyla) çalışır. Her sürümün ISO'su `surumler/` klasöründe saklanır (`LumanovOS-0.9.iso` …): ISO hem BIOS hem UEFI El Torito önyükleme girdisi içerir ve **canlı modda** açılır (sistem bölümü RAM'e okunur). Ayrıntılar `dist/OKUBENI.txt` dosyasında.

| Donanım | Destek |
|---|---|
| İşlemci | `x86_64` çok çekirdekli **SMP** (ACPI MADT + Local APIC zamanlayıcı + IPI, 16 çekirdeğe kadar), FPU/SSE bağlamı, `RDRAND` |
| Ekran | **UEFI GOP**, VESA VBE (BIOS) ya da Bochs BGA / VMware SVGA: 1280×800, 1024×768, 800×600 vb., 32 veya 24 bit. Framebuffer write-combining (PAT). |
| Disk | ATA/IDE (iki kanal, 4 disk; PCI bus-master **DMA**, yoksa PIO), AHCI/SATA, **NVMe** (M.2 SSD), **virtio-blk** ve **USB bellek** (xHCI / EHCI, kalıcı). Hiçbiri tanınmazsa (ör. CD/DVD) **canlı mod** (RAM diski). |
| USB | **xHCI (USB 3)** ve **EHCI (USB 2)**: yüksek hızlı aygıtlar, kontrol/bulk/periyodik kesme aktarımları, xHCI altında 4 kademe hub + TT, sıcak takma/çıkarma bildirimleri. HID klavye (TR-Q), rapor tanımlayıcılı fare (tekerlek, 5 tuş), mutlak tablet, BOT+SCSI depolama ve **USB Bluetooth HCI**. `lsdev` tümünü listeler. |
| Kablosuz | **USB Bluetooth HCI** (`E0/01/01`): klasik Inquiry (RSSI + EIR), BLE aktif tarama ve ad sorgulama (`kablosuz tara`). PCI/USB **Wi-Fi kart tanıma** (Intel `iwlwifi`, Realtek `rtw88/89`, Qualcomm `ath9k..12k`, Broadcom, MediaTek). |
| Ağ | Intel e1000, Realtek 8139/8169, virtio-net. Yığın: Ethernet, ARP, IPv4, ICMP, UDP, DHCP, DNS, SNTP, TCP istemci + sunucu. **TLS 1.3** (X25519, AES-128-GCM, ChaCha20-Poly1305) + **X.509 doğrulama** (RSA-4096 / ECDSA P-256 & P-384 zinciri, 172 Kök CA `/etc/sertifikalar.lca`). Komutlar: `ag`, `ping`, `host`, `http`, `indir`, `kablosuz`, `paylas` (VNC). |
| Ses | Intel HD Audio (otomatik kodek yolu) ve AC'97. Sistem sesleri ve PCM akışı (`SND_PLAY_PCM`). Komut: `ses`. |
| Güç | ACPI: MADT (çekirdek/APIC keşfi), FADT + DSDT `\_S5` ile kapatma, pil durumu, reset yazmacı / 8042 / 0xCF9 ile yeniden başlatma. |
| Açılış menüsü | Enter = masaüstü, **T** = metin modu (güvenli mod), **U** = USB sürücüsü kapalı (BIOS USB öykünmesi kalır). |

## Web, Ağ ve Linux Uyumluluk Özellikleri (v0.9)

- **Kurulum (`/bin/kurulum`):** ISO/CD'den canlı modda açılınca kendiliğinden gelen sihirbaz: hedef diski seçer, sistem bölümünü RAM kopyasından diske yazar, LumFS'yi diskin boyutuna büyütür (ref tablosu bölüm sonuna taşınır, en fazla 16 GB), önyükleme alanını (`/sistem/onyukleme.bin`: MBR + stage2 + kernel) yazar ve doğrular. Ham disk erişimi `SYS_BLK` ile (yalnızca canlı mod ya da root; çalışan sistemin diskine yazılamaz). ISO takılı kalırsa stage2 ilk diskte kurulu LumanovOS'u görür ve RAM kopyasını atlar. VirtualBox için `dist/virtualbox-kur.sh` / `.bat` sanal makineyi hazırlar.
- **Firefox ESR (`/bin/firefox`):** Alpine'nin derlenmiş Firefox ESR 115 sürümü, Linux katmanı ve `xsunucu` üzerinden değiştirilmeden çalışır: çok süreçli (e10s) içerik süreçleri, HTTPS, JavaScript JIT (Baseline + Ion), yazılımla WebRender, saydam açılır menüler, tekerlekle kaydırma. **En az 2 GB bellek** önerilir; QEMU'da (4 çekirdek, HVF) pencere ~15 sn, ilk sayfa ~20 sn'de açılır. Dock'tan ya da `firefox [adres]` ile açılır; `.html` dosyaları Dosyalar'dan Firefox'ta açılır. Eski yerli tarayıcı `arsiv/tarayici` altında saklanır (`LumanovJS` motoru libc içinde duruyor).
- **Linux `x86_64` Uyumluluk Katmanı ve X11 Sunucusu (`/bin/xsunucu`):**
  - Standart Linux `x86_64` dinamik (`PT_INTERP` `/lib/ld-musl-x86_64.so.1`) ve statik ELF64 ikilileri değiştirilmeden doğrudan çalışır.
  - Çekirdekte `syscall`/`swapgs`, `mmap`/`mprotect`/`mremap`, `fork`/`clone`/`vfork` (`pthread` iş parçacıkları + TLS, `posix_spawn`), `futex`, `epoll`/`eventfd`/`timerfd`, `poll`/`select`, `waitid`, adlandırılmış `/dev/shm` + `memfd`, `/proc/self/fd`, hem dosya yolu hem soyut adresli `AF_UNIX` soketleri ve **`SCM_RIGHTS` ile dosya tanıtıcı aktarımı** bulunur.
  - **Paylaşılan sayfa önbelleği:** salt okunur dosya eşlemeleri (ör. 130 MB'lık `libxul.so`) tüm süreçlerde aynı fiziksel sayfaları kullanır; yazılabilir yapılınca kopyalanır (copy-on-write). Dosya eşlemeleri **talep üzerine** yüklenir (`PTE_FILE`: sayfa ilk erişimde sayfa hatasıyla önbellekten eşlenir), kullanılmayan kısımlar diskten hiç okunmaz.
  - Oturum açılışında otomatik başlayan **`xsunucu`**, `/tmp/.X11-unix/X0` soketi üzerinden X11R6 çekirdek protokolünü sunar; gerçek `libX11.so.6` ve `libxcb.so.1` kullanan grafiksel Linux uygulamaları (GTK3, Firefox) doğrudan LumanovOS penceresi olarak masaüstünde açılır. Odak olayları (`FocusIn/Out`), gerçek ekran koordinatları, çerçevesiz ve 32 bit saydam açılır pencereler (menüler, ipuçları) desteklenir.
  - **MIT-SHM:** istemci görüntüyü System V paylaşılan belleğe (`shmget`/`shmat`) çizer, `xsunucu` aynı fiziksel sayfaları `SHM_MAP_LX` ile eşleyip doğrudan okur; görüntü sokete hiç kopyalanmaz. Yalnızca değişen dikdörtgen pencere sunucusuna gönderilir. Firefox'ta tam pencere animasyon ~3 FPS'ten ~30–55 FPS'e çıktı. Karşılaştırma için `/etc/xshm-yok` dosyası MIT-SHM'yi kapatır.
  - **Yazı tipleri (`/usr/share/fonts`):** Liberation, DejaVu Sans (semboller), Noto (Arapça, İbranice, Tayca, Korece Hangul alt kümesi), Droid Sans Fallback (Çince/Japonca) ve Droid (Hintçe, Ermenice, Gürcüce, Etiyopya); lisanslar `LISANS.txt`. Deneme sayfası: `~/Belgeler/diller.html`, FPS ölçümü: `~/Belgeler/fps.html`.
  - Hata ayıklama: `/etc/xdebug` dosyası varsa olaylar seri konsola yazılır; `/usr/bin/gtkolay` GTK olay test aracıdır.
- **Duvar Kâğıdı Galerisi:** Ayarlar > Görünüm > *Fotoğraf Duvar Kâğıtları* — internetten önizleme ve yüksek çözünürlüklü duvar kâğıdı indirme.
- **Ekran Paylaşımı (VNC):** Ayarlar > Ağ ya da `paylas ac <parola>`. `/bin/vncsunucu` RFB 3.3/3.7/3.8, DES parola doğrulaması ve 64×64 karo farkıyla uzaktan ekran/fare/klavye paylaşımı sağlar.

## Masaüstü

Masaüstü kullanıcı alanında çalışan **`/bin/windowserver`** sürecidir (`/etc/oturum` içindeki `masaustu=` satırıyla seçilir; `masaustu=yok` yazılırsa yalnız metin konsolu açılır). Pencere sunucusu çökerse çekirdek ekranı konsola geri verir ve oturum yöneticisi masaüstünü yeniden başlatır.

- **Çoklu kullanıcı:** `/etc/kullanicilar` ve tuzlu SHA-256 `/etc/parolalar`, kullanıcıya özel `/home/<ad>` (0700) ve `~/.ayarlar`.
- **IPC ve Pano:** Uygulamalar `windowserver` mesaj kapısı ve paylaşılan bellek (`SHM`) tamponlarıyla çizim yapar; `WS_CLIP_SET`/`WS_CLIP_GET` ile sistem genelinde metin kopyalama/yapıştırma (`Ctrl+C`/`Ctrl+V`) desteklenir.
- **Canlılık ve Görünüm:** Pencere açılış/kapanış/küçültme animasyonları (60–100 Hz), büyüteçli Dock, masaüstü widget'ları (analog saat, takvim, çok çekirdekli CPU/bellek kartı), sağ üst bildirimler, `Alt+Boşluk` uygulama arama, koyu/açık tema ve BGA/GOP çözünürlük yönetimi.

| Uygulama | Özellikler |
|---|---|
| Dosyalar | Gezinme, sağ tık menüsü (Aç / Çoğalt / Yeniden Adlandır / Çöpe At), CoW ile anında Çoğalt, Çöp Kutusu |
| Terminal | `sh` boru hattı (`|`), yönlendirme (`<`, `>`, `>>`), `/bin` + `/usr/bin` komut arama, 400 satır geçmiş |
| Not Defteri | UTF-8 metin düzenleme, `Ctrl+S`, `Ctrl+Home/End`, fare tekerleği |
| Hesap Makinesi | Sabit noktalı aritmetik, klavye desteği |
| Sistem İzleyici | Çok çekirdekli SMP CPU yüzdesi ve grafiği, bellek/disk kullanımı, süreç listesi ve Sonlandır |
| Sistem Ayarları | 12 bölüm: Görünüm, Ekran, Masaüstü ve Dock, Bildirimler, Ses, Ağ (DHCP + VNC), Klavye, Fare, Tarih ve Saat (NTP), Kullanıcılar, Depolama, Genel |
| Hakkında | İşlemci, SMP çekirdek sayısı, bellek, disk aygıtı, ekran sürücüsü |
| Tarayıcı | Çok sekmeli yerli web tarayıcısı: HTTPS (TLS 1.3 + X.509), HTML5/CSS Grid/Flex, `LumanovJS`, WebP/SVG/GIF/PNG/JPEG |
| X11 Sunucusu (`xsunucu`) | Arka plan X11R6 protokol sunucusu (`:0`); Linux grafik uygulamalarını LumanovOS pencerelerinde çalıştırır |
| Resimler | JPEG, PNG, WebP, GIF, QOI, BMP, TGA, PPM, ICO; yakınlaştırma, döndürme, sürükleme, küçük resim şeridi |
| Videolar | MP4 ve AVI (MJPEG + PCM ses), LMV1 (Lumanov video), WAV; ses senkronu, zaman çizelgesi, 0.5x/1x/2x hız |

## Mimari

```
 Ring 3   windowserver (root) ◄── mesaj kapıları + paylaşılan bellek ──► yerli uygulamalar (dosyalar, ayarlar, ...)
          xsunucu (:0)        ◄── AF_UNIX (/tmp/.X11-unix/X0) ─────────► Linux x86_64 ikilileri (musl, libX11, pthread)
          giris → sh  ls  cp  kablosuz  http  indir  ...
 ───────────────────── int 0x80 (LumanovOS ABI) / syscall (Linux ABI) ─────────────────────────────────────
 Ring 0   SMP zamanlayıcı (APIC) ─ syscall + Linux ABI (clone/futex/epoll/usock) ─ ELF64 + PT_INTERP yükleyici
          VMM ─ PMM ─ heap ─ IPC (shm + port) ─ init + oturum yöneticisi
          LumFS (CoW, sahip/izin) ─ blok katmanı (ATA / AHCI / NVMe / virtio / USB / RAM / MBR)
          USB: xHCI + EHCI ─ hub ─ HID ─ depolama ─ Bluetooth HCI;  ağ: e1000/RTL/virtio ─ TCP/IP;  ses: HDA/AC'97
          ekran aygıtı (UEFI GOP / VESA / BGA) ─ girdi aygıtı (KMSG_INPUT) ─ ACPI
```

## LumFS: APFS tarzı dosya sistemi

Her 4 KB bloğun referans sayacı vardır: `cp a b` veriyi kopyalamadan aynı blokları paylaşır (anında CoW klon), `mv a b` yalnız yolu değiştirir, paylaşılan bloğa yazıldığında yalnızca ilgili blok ayrışır ve `stat dosya` paylaşılan blok sayısını gösterir.

## Yol haritası

- [x] BIOS (`stage1`/`stage2`) ve yerel `x86_64` **UEFI (`BOOTX64.EFI`)** önyükleyiciler, hibrit canlı ISO
- [x] 64-bit kernel, GDT/TSS, IDT, **APIC + çok çekirdekli SMP**, PMM, VMM, kernel heap
- [x] Kesintili çoklu görev, süreç izolasyonu, kullanıcı modu (ring 3), çoklu kullanıcı ve dosya izinleri
- [x] LumFS CoW dosya sistemi; ATA, AHCI, NVMe, virtio-blk ve USB depolama sürücüleri
- [x] Masaüstü kullanıcı alanında (`windowserver`), IPC, animasyonlu compositor, büyüteçli dock, widget'lar, bildirimler, **pano (`Ctrl+C`/`Ctrl+V`)**
- [x] USB yığını: xHCI + EHCI, hub, HID klavye/fare/tablet, **USB Bluetooth HCI** ve kablosuz kart tanıma (`kablosuz`)
- [x] Ağ ve güvenlik: e1000/RTL8139/RTL8169/virtio-net, TCP/IP, DHCP/DNS/NTP, **TLS 1.3 + 172 Kök CA X.509 doğrulaması**, VNC sunucusu
- [x] Çoklu ortam: kenar yumuşatmalı yazı tipi, HD Audio + AC'97, **JPEG/PNG/WebP/SVG/GIF/ICO/QOI/BMP/TGA/PPM** ve **MP4/AVI/LMV1/WAV**
- [x] Sekmeli yerli web tarayıcısı + sıfırdan **`LumanovJS`** JavaScript motoru ve canlı DOM
- [x] **Linux `x86_64` uyumluluk katmanı** (`musl`, `pthread`, `futex`, `epoll`, `AF_UNIX`) ve **yerel X11 sunucusu (`xsunucu`)**
- [ ] **Sıradaki:** ARK sistem ajanı (kullanıcı modu servisi + IPC)
- [ ] Masaüstü sürükle-bırak ve uygulamalar arası zengin pano
- [ ] Kablosuz ağ: Wi-Fi ürün yazılımı (firmware) yükleme + 802.11 / WPA2 bağlantısı; USB 1.x (UHCI/OHCI)
