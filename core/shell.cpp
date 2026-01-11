// LumanovOS Desktop Shell
// SDL2 + Cairo + Pango based desktop environment

#include "libs/animation/animator.h"
#include "libs/core/event.h"
#include "libs/core/renderer.h"
#include "libs/core/window.h"
#include "libs/graphics/cairo_utils.h"
#include "libs/text/font_manager.h"
#include "libs/theme/theme.h"
#include "libs/ui/button.h"
#include "libs/ui/dock.h"
#include "libs/ui/label.h"
#include "libs/ui/panel.h"
#include "libs/ui/widget.h"


#include <cstdlib>
#include <iostream>
#include <memory>


using namespace LUI;

// Application paths
const char *appPaths[] = {"./bin/apps/files",    "./bin/apps/settings",
                          "./bin/apps/terminal", "./bin/apps/notepad",
                          "./bin/apps/browser",  "./bin/apps/monitor"};

// Global state
bool showSystemMenu = false;
Image wallpaper;
double menuAnimY = 0;

// System menu panel
class SystemMenu : public Panel {
public:
  SystemMenu() {
    setStyle(PanelStyle::Raised);
    setHasShadow(true);
    setBounds({0, 0, 200, 180});

    double y = 10;

    // Theme toggle
    auto themeBtn = std::make_shared<Button>(
        ThemeManager::instance().isDark() ? "Açık Tema" : "Koyu Tema");
    themeBtn->setBounds({10, y, 180, 36});
    themeBtn->setStyle(ButtonStyle::Ghost);
    themeBtn->onClick = [this, themeBtn]() {
      ThemeManager::instance().toggleDarkMode();
      themeBtn->setText(ThemeManager::instance().isDark() ? "Açık Tema"
                                                          : "Koyu Tema");
    };
    addChild(themeBtn);
    y += 40;

    // Settings
    auto settingsBtn = std::make_shared<Button>("Ayarlar");
    settingsBtn->setBounds({10, y, 180, 36});
    settingsBtn->setStyle(ButtonStyle::Ghost);
    settingsBtn->onClick = []() { system("./bin/apps/settings &"); };
    addChild(settingsBtn);
    y += 44;

    // Separator
    y += 10;

    // Restart
    auto restartBtn = std::make_shared<Button>("Yeniden Başlat");
    restartBtn->setBounds({10, y, 180, 36});
    restartBtn->setStyle(ButtonStyle::Ghost);
    restartBtn->onClick = []() { system("sudo reboot"); };
    addChild(restartBtn);
    y += 40;

    // Shutdown
    auto shutdownBtn = std::make_shared<Button>("Kapat");
    shutdownBtn->setBounds({10, y, 180, 36});
    shutdownBtn->setStyle(ButtonStyle::Danger);
    shutdownBtn->onClick = []() { system("sudo poweroff"); };
    addChild(shutdownBtn);
  }
};

// Mouse cursor drawing
void drawCursor(cairo_t *cr, double x, double y) {
  // Modern pointer cursor
  cairo_save(cr);
  cairo_translate(cr, x, y);

  // Shadow
  cairo_move_to(cr, 2, 2);
  cairo_line_to(cr, 2, 20);
  cairo_line_to(cr, 8, 14);
  cairo_line_to(cr, 14, 14);
  cairo_close_path(cr);
  cairo_set_source_rgba(cr, 0, 0, 0, 0.3);
  cairo_fill(cr);

  // White fill
  cairo_move_to(cr, 0, 0);
  cairo_line_to(cr, 0, 18);
  cairo_line_to(cr, 6, 12);
  cairo_line_to(cr, 12, 12);
  cairo_close_path(cr);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_fill_preserve(cr);

  // Black outline
  cairo_set_source_rgb(cr, 0, 0, 0);
  cairo_set_line_width(cr, 1.5);
  cairo_stroke(cr);

  cairo_restore(cr);
}

void loadWallpaper() {
  const char *paths[] = {"assets/wallpapers/default.png",
                         "assets/wallpapers/default.jpg", "images/1.jpg",
                         "images/default.jpg"};

  for (const char *path : paths) {
    if (wallpaper.loadFromFile(path)) {
      std::cout << "Wallpaper loaded: " << path << std::endl;
      return;
    }
  }
  std::cout << "No wallpaper found, using gradient" << std::endl;
}

int main() {
  // Create window
  Window window;
  WindowConfig config;
  config.width = 1280;
  config.height = 800;
  config.title = "LumanovOS Desktop";
  config.vsync = true;

  if (!window.create(config)) {
    std::cerr << "Failed to create window!" << std::endl;
    return 1;
  }

  // Hide system cursor
  SDL_ShowCursor(SDL_DISABLE);

  // Initialize font manager
  Fonts.init(window.getCairo());

  // Load wallpaper
  loadWallpaper();

  // Create UI components
  auto topPanel = std::make_shared<TopPanel>();
  topPanel->setBounds({0, 0, (double)window.getWidth(), 28});
  topPanel->setSystemName("LumanovOS");

  auto dock = std::make_shared<Dock>();

  // Add dock items
  dock->addItem({"Dosyalar", "F", Color(0, 122, 255)});
  dock->addItem({"Ayarlar", "S", Color(142, 142, 147)});
  dock->addItem({"Terminal", ">", Color(40, 40, 45)});
  dock->addItem({"Notepad", "N", Color(255, 204, 0)});
  dock->addItem({"Tarayıcı", "W", Color(255, 87, 51)});
  dock->addItem({"Monitor", "M", Color(76, 175, 80)});

  dock->onItemClicked = [&dock](int index) {
    system((std::string(appPaths[index]) + " &").c_str());
    dock->setItemRunning(index, true);
    dock->bounceItem(index);
  };

  auto systemMenu = std::make_shared<SystemMenu>();

  topPanel->onSystemMenuClicked = [&showSystemMenu]() {
    showSystemMenu = !showSystemMenu;
    Animate.animate(&menuAnimY, showSystemMenu ? 1.0 : 0.0, 0.2,
                    Easing::outQuad);
  };

  // Event handler
  EventHandler events;

  // Main loop
  Uint32 lastTime = SDL_GetTicks();

  while (window.isOpen()) {
    // Calculate delta time
    Uint32 currentTime = SDL_GetTicks();
    double dt = (currentTime - lastTime) / 1000.0;
    lastTime = currentTime;

    // Handle events
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      window.handleEvent(event);
      events.processEvent(event);
      Input::handleEvent(event);

      // Pass events to UI
      topPanel->handleEvent(event);
      dock->handleEvent(event);

      if (showSystemMenu) {
        systemMenu->handleEvent(event);

        // Close menu on click outside
        if (event.type == SDL_MOUSEBUTTONDOWN) {
          int mx = event.button.x;
          int my = event.button.y;
          Rect menuBounds = systemMenu->getAbsoluteBounds();
          if (!menuBounds.contains(mx, my)) {
            showSystemMenu = false;
            Animate.animate(&menuAnimY, 0.0, 0.15);
          }
        }
      }
    }

    // Update
    Input::update();
    Animate.update(dt);

    topPanel->update(dt);
    dock->update(dt);
    systemMenu->update(dt);

    // Update layout based on window size
    int w = window.getWidth();
    int h = window.getHeight();

    topPanel->setBounds({0, 0, (double)w, 28});
    dock->setBounds({0, (double)h - 80, (double)w, 80});
    systemMenu->setBounds({(double)w - 210, 30, 200, 180});

    // Begin frame
    window.beginFrame();
    cairo_t *cr = window.getCairo();

    // Draw wallpaper or gradient
    if (wallpaper.isLoaded()) {
      wallpaper.drawScaled(cr, {0, 0, (double)w, (double)h}, false);
    } else {
      // Gradient background
      cairo_pattern_t *gradient = cairo_pattern_create_linear(0, 0, 0, h);
      if (CurrentTheme.isDark) {
        cairo_pattern_add_color_stop_rgb(gradient, 0, 0.1, 0.1, 0.15);
        cairo_pattern_add_color_stop_rgb(gradient, 1, 0.05, 0.05, 0.08);
      } else {
        cairo_pattern_add_color_stop_rgb(gradient, 0, 0.9, 0.9, 0.95);
        cairo_pattern_add_color_stop_rgb(gradient, 1, 0.8, 0.85, 0.9);
      }
      cairo_rectangle(cr, 0, 0, w, h);
      cairo_set_source(cr, gradient);
      cairo_fill(cr);
      cairo_pattern_destroy(gradient);
    }

    // Draw UI components
    topPanel->draw(cr);
    dock->draw(cr);

    // System menu with animation
    if (menuAnimY > 0.01) {
      cairo_save(cr);
      Rect menuBounds = systemMenu->getBounds();
      cairo_translate(cr, 0, -menuBounds.height * (1 - menuAnimY));

      double alpha = menuAnimY;
      cairo_push_group(cr);
      systemMenu->draw(cr);
      cairo_pop_group_to_source(cr);
      cairo_paint_with_alpha(cr, alpha);

      cairo_restore(cr);
    }

    // Draw custom cursor
    int mx, my;
    SDL_GetMouseState(&mx, &my);
    drawCursor(cr, mx, my);

    // End frame
    window.endFrame();

    Input::endFrame();
  }

  return 0;
}
