// LumanovOS Terminal Application

#include "libs/animation/animator.h"
#include "libs/core/event.h"
#include "libs/core/window.h"
#include "libs/text/font_manager.h"
#include "libs/theme/theme.h"


#include <string>
#include <vector>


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
  config.width = 700;
  config.height = 450;
  config.title = "Terminal";

  if (!window.create(config))
    return 1;
  SDL_ShowCursor(SDL_DISABLE);

  Fonts.init(window.getCairo());

  std::vector<std::string> lines;
  lines.push_back("LumanovOS Terminal v2.0");
  lines.push_back("Hoş geldiniz!");
  lines.push_back("");

  std::string currentInput;
  std::string prompt = "lumanov@desktop:~$ ";

  double cursorBlink = 0;
  bool cursorVisible = true;

  SDL_StartTextInput();

  Uint32 lastTime = SDL_GetTicks();

  while (window.isOpen()) {
    Uint32 currentTime = SDL_GetTicks();
    double dt = (currentTime - lastTime) / 1000.0;
    lastTime = currentTime;

    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      window.handleEvent(event);

      if (event.type == SDL_TEXTINPUT) {
        currentInput += event.text.text;
      }

      if (event.type == SDL_KEYDOWN) {
        if (event.key.keysym.sym == SDLK_RETURN) {
          lines.push_back(prompt + currentInput);

          if (currentInput == "clear") {
            lines.clear();
          } else if (currentInput == "help") {
            lines.push_back("Komutlar: clear, help, exit, whoami, date");
          } else if (currentInput == "exit") {
            window.close();
          } else if (currentInput == "whoami") {
            lines.push_back("lumanov");
          } else if (currentInput == "date") {
            lines.push_back("2026-01-11");
          } else if (!currentInput.empty()) {
            lines.push_back("Komut bulunamadı: " + currentInput);
          }

          currentInput.clear();
        } else if (event.key.keysym.sym == SDLK_BACKSPACE &&
                   !currentInput.empty()) {
          currentInput.pop_back();
        }
      }
    }

    // Cursor blink
    cursorBlink += dt;
    if (cursorBlink > 0.5) {
      cursorBlink = 0;
      cursorVisible = !cursorVisible;
    }

    int w = window.getWidth();
    int h = window.getHeight();

    window.beginFrame();
    cairo_t *cr = window.getCairo();

    // Dark terminal background
    Renderer::fillRect(cr, {0, 0, (double)w, (double)h}, Color(20, 20, 25));

    // Title bar
    Renderer::fillRect(cr, {0, 0, (double)w, 28}, Color(30, 30, 35));

    TextStyle titleStyle;
    titleStyle.fontSize = 12;
    titleStyle.fontFamily = "monospace";
    titleStyle.color = Color(200, 200, 200);
    Fonts.drawText(cr, "Terminal", 12, 7, titleStyle);

    // Terminal content
    TextStyle textStyle;
    textStyle.fontSize = 13;
    textStyle.fontFamily = "monospace";
    textStyle.color = Color(0, 255, 100);

    double y = 40;

    // Show last N lines that fit
    int maxLines = (h - 50) / 18;
    int startLine = std::max(0, (int)lines.size() - maxLines + 1);

    for (int i = startLine; i < (int)lines.size(); i++) {
      Fonts.drawText(cr, lines[i], 10, y, textStyle);
      y += 18;
    }

    // Current input line
    std::string inputLine = prompt + currentInput;
    Fonts.drawText(cr, inputLine, 10, y, textStyle);

    // Blinking cursor
    if (cursorVisible) {
      TextMetrics metrics = Fonts.measureText(cr, inputLine, textStyle);
      Renderer::fillRect(cr, {10 + metrics.width, y, 8, 16},
                         Color(0, 255, 100));
    }

    int mx, my;
    SDL_GetMouseState(&mx, &my);
    drawCursor(cr, mx, my);

    window.endFrame();
  }

  SDL_StopTextInput();

  return 0;
}
