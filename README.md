# LumanovOS Desktop Environment

Modern, modüler masaüstü ortamı. **SDL2 + Cairo + Pango** ile geliştirildi.

![LumanovOS Logo](assets/logo.png)

## 🌟 Özellikler

- **Modern Teknoloji Stack**: SDL2 + Cairo + Pango (Raylib'den geçiş)
- **Profesyonel Font Rendering**: Pango ile mükemmel Türkçe karakter desteği
- **Animasyonlu UI**: Yumuşak easing fonksiyonları ve spring physics
- **Modüler Mimari**: Her uygulama ayrı binary olarak çalışır
- **Ortak UI Kütüphanesi**: Tutarlı tasarım ve tema desteği
- **Koyu/Açık Tema**: Apple tarzı modern renk paleti
- **6 Dahili Uygulama**: Files, Settings, Terminal, Notepad, Browser, Monitor

## 📁 Proje Yapısı

```
lumanovos/
├── libs/
│   ├── core/              # SDL2 pencere, event, renderer
│   ├── graphics/          # Cairo utils, renkler
│   ├── text/              # Pango font manager, text layout
│   ├── animation/         # Tween, easing, animator
│   ├── theme/             # Tema sistemi
│   └── ui/                # Widget, Button, Label, Panel, vb.
├── core/
│   └── shell.cpp          # Ana masaüstü (dock, panel, menü)
├── apps/                  # Uygulamalar
│   ├── files/             # Dosya Yöneticisi
│   ├── settings/          # Ayarlar
│   ├── terminal/          # Terminal Emülatörü
│   ├── notepad/           # Metin Editörü
│   ├── browser/           # Web Tarayıcı Başlatıcı
│   └── monitor/           # Sistem Monitörü
├── assets/                # Görseller ve fontlar
├── CMakeLists.txt         # CMake build sistemi
└── build.sh               # Derleme scripti
```

## 🔨 Derleme

### Gereksinimler

```bash
# Ubuntu/Debian
sudo apt install \
    libsdl2-dev \
    libsdl2-image-dev \
    libcairo2-dev \
    libpango1.0-dev \
    librsvg2-dev \
    libfontconfig1-dev \
    cmake \
    build-essential
```

### Kurulum

```bash
# Projeyi klonla
git clone https://github.com/rglomen/lumanovos.git
cd lumanovos

# Derle (otomatik bağımlılık kontrolü yapar)
chmod +x build.sh
./build.sh
```

### Çalıştırma

```bash
./bin/lumanovos-shell
```

## 🎯 Uygulamalar

| Uygulama | Açıklama | Konum |
|----------|----------|-------|
| **Files** | Dosya gezgini | `./bin/apps/files` |
| **Settings** | Tema, parlaklık, ses ayarları | `./bin/apps/settings` |
| **Terminal** | Komut satırı emülatörü | `./bin/apps/terminal` |
| **Notepad** | Metin editörü | `./bin/apps/notepad` |
| **Browser** | Firefox web sayfası açıcı | `./bin/apps/browser` |
| **Monitor** | CPU, RAM, Disk izleme | `./bin/apps/monitor` |

## 🎨 UI Bileşenleri

| Widget | Açıklama |
|--------|----------|
| `Button` | Primary, Secondary, Ghost, Danger stilleri |
| `Label` | Metin gösterimi |
| `Panel` | Container widget |
| `TextBox` | Metin girişi, selection, clipboard |
| `Slider` | Değer seçici, animasyonlu |
| `ListView` | Scrollable liste |
| `Dock` | Uygulama başlatıcı |
| `TopPanel` | Üst menü bar |

## 🖱️ Kullanım

- **Dock**: Ekranın altında, uygulamaları başlatmak için tıkla
- **Üst Panel**: Sol üstte sistem adı, ortada saat, sağda sistem menüsü
- **Sistem Menüsü**: Tema değiştirme, ayarlar, yeniden başlat, kapat

## 📝 Geliştirme

### Yeni Widget Oluşturma

```cpp
#include "libs/ui/widget.h"

class MyWidget : public LUI::Widget {
public:
    void draw(cairo_t* cr) override {
        Rect rect = getAbsoluteBounds();
        Renderer::fillRoundedRect(cr, rect, 8, CurrentTheme.accent);
    }
};
```

### Animasyon Kullanımı

```cpp
#include "libs/animation/animator.h"

double myValue = 0;
Animate.animate(&myValue, 100.0, 0.5, Easing::outQuad);
```

## 📜 Lisans

MIT License - Serbestçe kullanın ve değiştirin.

---

**LumanovOS v2.0** - SDL2 + Cairo + Pango ile modern masaüstü deneyimi.