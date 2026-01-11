// LumanovOS Browser Launcher

#include "libs/animation/animator.h"
#include "libs/core/event.h"
#include "libs/core/window.h"
#include "libs/text/font_manager.h"
#include "libs/theme/theme.h"
#include "libs/ui/button.h"
#include "libs/ui/textbox.h"


#include <cstdlib>
#include <string>

using namespace LUI;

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
  config.width = 500;
  config.height = 200;
  config.title = "Web Tarayıcı";

  if (!window.create(config))
    return 1;
  SDL_ShowCursor(SDL_DISABLE);

  Fonts.init(window.getCairo());

  auto urlBox = std::make_shared<TextBox>();
  urlBox->setText("https://www.google.com");
  urlBox->setPlaceholder("URL girin...");

  auto goButton = std::make_shared<Button>("Aç");
  goButton->setStyle(ButtonStyle::Primary);

  std::string statusMessage;

  goButton->onClick = [&]() {
    std::string url = urlBox->getText();
    if (!url.empty()) {
      std::string cmd = "firefox \"" + url + "\" &";
      int result = system(cmd.c_str());
      if (result == 0) {
        statusMessage = "Firefox açılıyor...";
      } else {
        statusMessage = "Firefox bulunamadı, chromium deneniyor...";
        cmd = "chromium \"" + url + "\" &";
        system(cmd.c_str());
      }
    }
  };

  urlBox->onEnter = [&]() { goButton->onClick(); };

  Uint32 lastTime = SDL_GetTicks();

  while (window.isOpen()) {
    Uint32 currentTime = SDL_GetTicks();
    double dt = (currentTime - lastTime) / 1000.0;
    lastTime = currentTime;

    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      window.handleEvent(event);
      Input::handleEvent(event);
      urlBox->handleEvent(event);
      goButton->handleEvent(event);
    }

    Input::update();
    Animate.update(dt);
    urlBox->update(dt);
    goButton->update(dt);

    int w = window.getWidth();
    int h = window.getHeight();

    urlBox->setBounds({20, 80, (double)w - 120, 40});
    goButton->setBounds({(double)w - 90, 80, 70, 40});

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
    Fonts.drawText(cr, "Web Tarayıcı", 15, 8, titleStyle);

    // Instructions
    TextStyle infoStyle;
    infoStyle.fontSize = 13;
    infoStyle.fontFamily = "Sans";
    infoStyle.color = CurrentTheme.textSecondary;
    Fonts.drawText(cr, "Web adresi girin ve Firefox'ta açın:", 20, 50,
                   infoStyle);

    urlBox->draw(cr);
    goButton->draw(cr);

    // Status message
    if (!statusMessage.empty()) {
      TextStyle statusStyle;
      statusStyle.fontSize = 12;
      statusStyle.fontFamily = "Sans";
      statusStyle.color = CurrentTheme.success;
      Fonts.drawText(cr, statusMessage, 20, 140, statusStyle);
    }

    int mx, my;
    SDL_GetMouseState(&mx, &my);
    drawCursor(cr, mx, my);

    window.endFrame();
    Input::endFrame();
  }

  return 0;
}
