// LumanovOS Settings Application

#include "libs/animation/animator.h"
#include "libs/core/event.h"
#include "libs/core/window.h"
#include "libs/text/font_manager.h"
#include "libs/theme/theme.h"
#include "libs/ui/button.h"
#include "libs/ui/label.h"
#include "libs/ui/panel.h"
#include "libs/ui/slider.h"
#include "libs/ui/widget.h"


using namespace LUI;

enum SettingsTab {
  TAB_APPEARANCE,
  TAB_BACKGROUND,
  TAB_SOUND,
  TAB_SYSTEM,
  TAB_ABOUT
};

const char *tabNames[] = {"Görünüm", "Arkaplan", "Ses", "Sistem", "Hakkında"};

void drawCursor(cairo_t *cr, double x, double y) {
  cairo_save(cr);
  cairo_translate(cr, x, y);
  cairo_move_to(cr, 0, 0);
  cairo_line_to(cr, 0, 18);
  cairo_line_to(cr, 6, 12);
  cairo_line_to(cr, 12, 12);
  cairo_close_path(cr);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_fill_preserve(cr);
  cairo_set_source_rgb(cr, 0, 0, 0);
  cairo_set_line_width(cr, 1.5);
  cairo_stroke(cr);
  cairo_restore(cr);
}

int main() {
  Window window;
  WindowConfig config;
  config.width = 650;
  config.height = 450;
  config.title = "Ayarlar";

  if (!window.create(config))
    return 1;
  SDL_ShowCursor(SDL_DISABLE);

  Fonts.init(window.getCairo());

  int currentTab = TAB_APPEARANCE;
  double tabAnimations[5] = {1, 0, 0, 0, 0};

  // Sliders
  auto brightnessSlider = std::make_shared<Slider>();
  brightnessSlider->setRange(0, 100);
  brightnessSlider->setValue(80);
  brightnessSlider->setShowValue(true);

  auto volumeSlider = std::make_shared<Slider>();
  volumeSlider->setRange(0, 100);
  volumeSlider->setValue(70);
  volumeSlider->setShowValue(true);

  Uint32 lastTime = SDL_GetTicks();

  while (window.isOpen()) {
    Uint32 currentTime = SDL_GetTicks();
    double dt = (currentTime - lastTime) / 1000.0;
    lastTime = currentTime;

    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      window.handleEvent(event);
      Input::handleEvent(event);

      if (currentTab == TAB_APPEARANCE) {
        brightnessSlider->handleEvent(event);
      } else if (currentTab == TAB_SOUND) {
        volumeSlider->handleEvent(event);
      }
    }

    Input::update();
    Animate.update(dt);
    brightnessSlider->update(dt);
    volumeSlider->update(dt);

    int w = window.getWidth();
    int h = window.getHeight();

    window.beginFrame();
    cairo_t *cr = window.getCairo();

    // Background
    Renderer::fillRect(cr, {0, 0, (double)w, (double)h}, CurrentTheme.windowBg);

    // Title bar
    Renderer::fillRect(cr, {0, 0, (double)w, 32}, CurrentTheme.windowHeader);

    TextStyle titleStyle;
    titleStyle.fontSize = 14;
    titleStyle.fontFamily = "Sans";
    titleStyle.weight = FontWeight::Medium;
    titleStyle.color = CurrentTheme.textPrimary;
    Fonts.drawText(cr, "Ayarlar", 15, 8, titleStyle);

    // Sidebar
    double sidebarWidth = 140;
    Renderer::fillRect(cr, {0, 32, sidebarWidth, (double)h - 32},
                       CurrentTheme.backgroundSecondary);

    // Tab buttons
    for (int i = 0; i < 5; i++) {
      Rect tabRect = {0, 32 + (double)i * 40, sidebarWidth, 40};
      bool hover = tabRect.contains(Input::mouseX(), Input::mouseY());

      if (i == currentTab) {
        Renderer::fillRect(cr, tabRect, CurrentTheme.accent);
      } else if (hover) {
        Renderer::fillRect(cr, tabRect, CurrentTheme.surfaceHover);
      }

      TextStyle tabStyle;
      tabStyle.fontSize = 13;
      tabStyle.fontFamily = "Sans";
      tabStyle.color =
          (i == currentTab) ? Color(255, 255, 255) : CurrentTheme.textPrimary;
      tabStyle.align = TextAlign::Left;
      tabStyle.valign = TextVAlign::Middle;

      Fonts.drawTextInRect(cr, tabNames[i],
                           {15, tabRect.y, sidebarWidth - 20, 40}, tabStyle);

      if (hover && Input::mousePressed(MouseButton::Left)) {
        currentTab = (SettingsTab)i;
      }
    }

    // Content area
    double contentX = sidebarWidth + 20;
    double contentY = 50;
    double contentW = w - sidebarWidth - 40;

    TextStyle labelStyle;
    labelStyle.fontSize = 14;
    labelStyle.fontFamily = "Sans";
    labelStyle.color = CurrentTheme.textPrimary;

    TextStyle descStyle;
    descStyle.fontSize = 12;
    descStyle.fontFamily = "Sans";
    descStyle.color = CurrentTheme.textSecondary;

    switch (currentTab) {
    case TAB_APPEARANCE: {
      Fonts.drawText(cr, "Görünüm Ayarları", contentX, contentY, labelStyle);
      contentY += 40;

      // Theme toggle
      Fonts.drawText(cr, "Tema:", contentX, contentY, descStyle);

      Rect darkBtn = {contentX + 100, contentY - 5, 80, 30};
      Rect lightBtn = {contentX + 190, contentY - 5, 80, 30};

      bool isDark = CurrentTheme.isDark;

      Renderer::fillRoundedRect(
          cr, darkBtn, 6, isDark ? CurrentTheme.accent : CurrentTheme.surface);
      Renderer::fillRoundedRect(cr, lightBtn, 6,
                                !isDark ? CurrentTheme.accent
                                        : CurrentTheme.surface);

      TextStyle btnStyle;
      btnStyle.fontSize = 12;
      btnStyle.fontFamily = "Sans";
      btnStyle.color = Color(255, 255, 255);
      btnStyle.align = TextAlign::Center;
      btnStyle.valign = TextVAlign::Middle;

      Fonts.drawTextInRect(cr, "Koyu", darkBtn, btnStyle);
      btnStyle.color =
          !isDark ? Color(255, 255, 255) : CurrentTheme.textPrimary;
      Fonts.drawTextInRect(cr, "Açık", lightBtn, btnStyle);

      if (darkBtn.contains(Input::mouseX(), Input::mouseY()) &&
          Input::mousePressed(MouseButton::Left)) {
        ThemeManager::instance().setTheme("dark");
      }
      if (lightBtn.contains(Input::mouseX(), Input::mouseY()) &&
          Input::mousePressed(MouseButton::Left)) {
        ThemeManager::instance().setTheme("light");
      }

      contentY += 50;

      // Brightness
      Fonts.drawText(cr, "Parlaklık:", contentX, contentY, descStyle);
      brightnessSlider->setBounds({contentX + 100, contentY - 5, 200, 24});
      brightnessSlider->draw(cr);

      break;
    }

    case TAB_SOUND: {
      Fonts.drawText(cr, "Ses Ayarları", contentX, contentY, labelStyle);
      contentY += 40;

      Fonts.drawText(cr, "Ana Ses:", contentX, contentY, descStyle);
      volumeSlider->setBounds({contentX + 100, contentY - 5, 200, 24});
      volumeSlider->draw(cr);

      break;
    }

    case TAB_ABOUT: {
      Fonts.drawText(cr, "LumanovOS Hakkında", contentX, contentY, labelStyle);
      contentY += 40;

      Fonts.drawText(cr, "Versiyon: 2.0.0", contentX, contentY, descStyle);
      contentY += 25;
      Fonts.drawText(cr, "SDL2 + Cairo + Pango", contentX, contentY, descStyle);
      contentY += 25;
      Fonts.drawText(cr, "Modern, hafif masaüstü ortamı", contentX, contentY,
                     descStyle);

      break;
    }

    default: {
      Fonts.drawText(cr, "Bu bölüm geliştiriliyor...", contentX, contentY,
                     descStyle);
      break;
    }
    }

    int mx, my;
    SDL_GetMouseState(&mx, &my);
    drawCursor(cr, mx, my);

    window.endFrame();
    Input::endFrame();
  }

  return 0;
}
