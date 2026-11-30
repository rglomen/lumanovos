# LumanovOS'a Katkı Rehberi

Hoş geldin! Bu rehber ilk katkını yapman için gereken her şeyi anlatıyor. Takıldığın yerde bir *issue* açıp sormaktan çekinme; soru sormak da katkıdır.

## 1. Ortamı kur

```sh
git clone https://github.com/<kullanici-adin>/LumanovOS.git
cd LumanovOS
make hazirla      # Zig 0.13 + NASM (tools/ altına)
make linux        # Firefox ve Linux kütüphaneleri (isteğe bağlı, ~270 MB)
make && make run
```

Windows kullanıyorsan WSL (Ubuntu) içinde aynı komutlar çalışır; QEMU'yu Windows tarafına kurup `build/lumanov.img`'i açabilirsin.

## 2. Nereden başlamalı?

| Yapmak istediğin | Bakman gereken yer |
|---|---|
| Masaüstü uygulaması | `app/` (örnek: `sayac.c`, `hesap.c`), API: `system/libc/include/ui.h` |
| Terminal komutu | `systemapp/` (örnek: `cat.c`, `ls.c`) |
| Masaüstü / Dock / pencereler | `system/windowserver/windowserver.c` |
| Sürücü | `driver/` (örnek: `rtl8139.c` en kısa ağ sürücüsü) |
| Çekirdek | `Kernel/` (sistem çağrıları: `syscall.c`, bellek: `vmm.c`, zamanlayıcı: `task.c`) |
| Linux uyumluluğu / Firefox | `Kernel/linux_abi.c`, X11 sunucusu: `app/xsunucu.c` |

Yeni dosya eklemek için Makefile'a dokunman gerekmez: `app/` ve `systemapp/` altındaki her `.c` dosyası otomatik olarak `/bin/<ad>` olur.

## 3. Kod kuralları

- **Dil:** C11 (çekirdek ve uygulamalar), NASM (önyükleyici). Standart C kütüphanesi yok; `system/libc` bizim.
- **Adlar:** Fonksiyon ve değişken adları ASCII (`ciz`, `dosya_ac` ya da İngilizce). Arayüzde görünen metinler doğru Türkçe karakterlerle (`"Yeniden Başlat"`).
- **Yorumlar:** Türkçe, kısa ve "neden"i anlatan.
- **Biçim:** 4 boşluk girinti, satır ~120 karakter, mevcut dosyanın tarzına uy.
- **Uyarısız derleme:** `make` yeni uyarı üretmemeli.
- **Güvenlik:** Kullanıcıdan gelen işaretçileri çekirdekte mutlaka `uok()` ile kontrol et; root yetkisi gereken işlerde `current->uid` denetimi yap.

## 4. Test et

- `make run`: elle dene.
- `make run-nogui`: seri konsoldan komut gir, çekirdek kayıtlarını oku.
- Çökme olursa seri konsolda `[kernel] ... sonlandirildi` satırı, adres ve (Linux programlarında) kütüphane + ofset yazar.
- Çekirdeğe dokunduysan şunları da dene: `make run-usb` (USB'den açılış), `make iso && make run-iso` (canlı mod).
- Gerçek donanımda denediysen sonucunu PR açıklamasına yaz; bu çok değerli.

## 5. Pull request

1. Dal aç: `git checkout -b kisa-aciklama`
2. Küçük ve tek konulu commit'ler. Mesaj Türkçe ya da İngilizce: `ayarlar: klavye düzeni seçimi eklendi`
3. PR açıklamasına ne yaptığını, nasıl test ettiğini ve (arayüzse) bir ekran görüntüsü ekle.

## Davranış

Burada herkes öğreniyor. Kibar ol, yeni başlayanlara sabırla yardım et, kodu eleştir, insanı değil.
