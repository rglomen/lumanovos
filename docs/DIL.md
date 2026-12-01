# Dil sistemi (çeviri)

LumanovOS'un kaynak dili **Türkçe**dir. Arayüz metinleri kodda `_()` ile işaretlenir; çeviriler
derleme gerektirmeyen düz metin dosyalarındadır. Yeni bir dil eklemek için **bir dosya eklemek yeter**.

```
rootfs/usr/share/lumanov/dil/
├── sablon.dil     # make dil ile üretilir: çevrilecek tüm metinler (elle düzenlenmez)
├── en.dil         # English
└── <kod>.dil      # yeni diller: de.dil, az.dil, fr.dil ...
```

## Yeni dil eklemek

```sh
python3 tools/dil.py yeni de Deutsch     # rootfs/usr/share/lumanov/dil/de.dil (tüm metinler, sağ taraf boş)
# de.dil dosyasında her satırın "=>" sağını doldur
make dil                                 # şablonu tazele, denetle, çeviri oranını göster
```

Dosya biçimi (UTF-8, satır başına bir çeviri):

```
# yorum
@kod: de
@ad: Deutsch
Dosyalar => Dateien
%d öğe seçildi => %d Elemente ausgewählt
Satır\nikinci satır => Zeile\nzweite Zeile
```

- Sol taraf koddaki Türkçe metnin **birebir** aynısıdır, sağ taraf çevirisi. Ayırıcı ` => ` (boşluklu).
- Çevirisi boş ya da hiç olmayan metin Türkçe görünür: yarım çeviri de çalışır.
- `%s`, `%d`, `%lu` gibi biçim belirteçleri **aynı sırada ve aynı sayıda** kalmalıdır
  (`tools/dil.py kontrol` uyumsuzlukları yakalar; uyumsuz satır uygulamayı çökertebilir).
- `\n` satır sonu, `\t` sekme (menülerde kısayol ayırıcısı: `Kapat…\tAlt+Q`).
- Dosya ISO'ya ve kurulu sisteme `make lnx` / `make lnx-iso` ile girer; yerli sürümde `make`.

Dil, **Sistem Ayarları > Genel > Dil** bölümünde listelenir (dosyadaki `@ad`). Kurulum sihirbazı da
kurulu dilleri gösterir. Seçim sırası: kullanıcının `~/.ayarlar` dosyasındaki `dil=` → sistem
geneli `/etc/sistem.conf` `dil=` (giriş ekranı; yönetici değiştirir) → `LANG` → Türkçe.

## Kodda metin işaretlemek

```c
#include "ui.h"

ui_button(c, r, _("Kaydet"), true);                          /* düz metin */
snprintf(t, sizeof t, _("%d öğe seçildi"), n);               /* biçimli metin: biçim dizgisi çevrilir */

static const char *gunler[] = {N_("Pazar"), N_("Pazartesi")}; /* sabit dizi: N_ yalnız işaret koyar */
gfx_text(c, x, y, _(gunler[i]), UI_TEXT);                    /* ...kullanırken _() ile çevrilir */
```

- `ui_button`, `ui_segment` ve açılır menü öğeleri etiketlerini kendileri çevirir; `N_()` dizileri
  doğrudan verilebilir.
- **Cümleyi parçalardan kurma.** `_("%d öğe %s")` + `"kesildi"` gibi birleştirmeler başka dillerde
  kelime sırası değiştiği için çevrilemez; her durum için tam cümle yaz:
  `cut ? _("%d öğe kesildi.") : _("%d öğe kopyalandı.")`.
- Aynı Türkçe kelime farklı anlamlarda kullanılıyorsa (ör. "Kapat" = *Close* / *Shut Down*)
  metni ayırt et ("Sistemi Kapat"), yoksa tek çeviri her yerde görünür.
- Dosya yolları, ayar anahtarları (`saat24`), komut adları ve günlük (`printf`) çıktıları **çevrilmez**.
- Değişiklikten sonra `make dil` çalıştır; yeni metinler şablona eklenir, eksikler
  `python3 tools/dil.py guncelle en` ile dil dosyasının sonuna `# EKSIK` olarak eklenir.

## Kapsam

Pencere sunucusu (menüler, Dock, uygulama çekmecesi, giriş/kilit ekranı, bildirimler, widget'lar),
Sistem Ayarları, Dosyalar, Kurulum, Not Defteri, Resimler, Videolar, Sistem İzleyici, Hakkında,
Hesap Makinesi, Terminal penceresi. Komut satırı araçları (`ls`, `sudo` ...) ve kabuk mesajları
şimdilik Türkçedir. Linux uygulamaları (Firefox) dili `LANG` değişkeninden alır
(kurulumda `/etc/locale.conf`).
