// LumanovOS Notepad Application

#include "libs/animation/animator.h"
#include "libs/core/event.h"
#include "libs/core/window.h"
#include "libs/text/font_manager.h"
#include "libs/text/text_layout.h"
#include "libs/theme/theme.h"


#include <fstream>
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
  config.width = 600;
  config.height = 450;
  config.title = "Not Defteri";

  if (!window.create(config))
    return 1;
  SDL_ShowCursor(SDL_DISABLE);

  Fonts.init(window.getCairo());

  std::string content;
  int cursorPos = 0;
  double cursorBlink = 0;
  bool cursorVisible = true;
  bool modified = false;

  TextLayout textLayout;
  TextStyle textStyle;
  textStyle.fontSize = 14;
  textStyle.fontFamily = "monospace";
  textStyle.color = CurrentTheme.textPrimary;
  textLayout.setStyle(textStyle);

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
        content.insert(cursorPos, event.text.text);
        cursorPos += strlen(event.text.text);
        modified = true;
        cursorBlink = 0;
        cursorVisible = true;
      }

      if (event.type == SDL_KEYDOWN) {
        SDL_Keycode key = event.key.keysym.sym;
        bool ctrl = event.key.keysym.mod & KMOD_CTRL;

        switch (key) {
        case SDLK_LEFT:
          if (cursorPos > 0)
            cursorPos--;
          break;
        case SDLK_RIGHT:
          if (cursorPos < (int)content.length())
            cursorPos++;
          break;
        case SDLK_BACKSPACE:
          if (cursorPos > 0) {
            content.erase(cursorPos - 1, 1);
            cursorPos--;
            modified = true;
          }
          break;
        case SDLK_DELETE:
          if (cursorPos < (int)content.length()) {
            content.erase(cursorPos, 1);
            modified = true;
          }
          break;
        case SDLK_RETURN:
          content.insert(cursorPos, "\n");
          cursorPos++;
          modified = true;
          break;
        case SDLK_HOME:
          cursorPos = 0;
          break;
        case SDLK_END:
          cursorPos = content.length();
          break;
        case SDLK_s:
          if (ctrl) {
            std::ofstream file("untitled.txt");
            if (file.is_open()) {
              file << content;
              file.close();
              modified = false;
            }
          }
          break;
        }
        cursorBlink = 0;
        cursorVisible = true;
      }
    }

    Animate.update(dt);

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

    // Background
    Renderer::fillRect(cr, {0, 0, (double)w, (double)h}, CurrentTheme.windowBg);

    // Title bar
    Renderer::fillRect(cr, {0, 0, (double)w, 32}, CurrentTheme.windowHeader);

    TextStyle titleStyle;
    titleStyle.fontSize = 14;
    titleStyle.fontFamily = "Sans";
    titleStyle.weight = FontWeight::Medium;
    titleStyle.color = CurrentTheme.textPrimary;

    std::string title = "Not Defteri";
    if (modified)
      title += " *";
    Fonts.drawText(cr, title, 15, 8, titleStyle);

    // Editor area
    double editorX = 10;
    double editorY = 45;
    double editorW = w - 20;
    double editorH = h - 55;

    Renderer::fillRoundedRect(cr, {editorX, editorY, editorW, editorH}, 4,
                              CurrentTheme.background);

    // Clip to editor
    cairo_save(cr);
    cairo_rectangle(cr, editorX, editorY, editorW, editorH);
    cairo_clip(cr);

    // Draw content
    textStyle.color = CurrentTheme.textPrimary;
    textLayout.setStyle(textStyle);
    textLayout.setText(content);
    textLayout.setWidth(editorW - 20);
    textLayout.setWrap(true);
    textLayout.layout(cr);
    textLayout.draw(cr, editorX + 10, editorY + 10);

    // Draw cursor
    if (cursorVisible) {
      Rect cursorRect = textLayout.getCursorRect(cursorPos);
      Renderer::fillRect(cr,
                         {editorX + 10 + cursorRect.x,
                          editorY + 10 + cursorRect.y, 2, cursorRect.height},
                         CurrentTheme.accent);
    }

    cairo_restore(cr);

    // Status bar
    Renderer::fillRect(cr, {0, (double)h - 24, (double)w, 24},
                       CurrentTheme.panelBg);

    TextStyle statusStyle;
    statusStyle.fontSize = 11;
    statusStyle.fontFamily = "Sans";
    statusStyle.color = CurrentTheme.textSecondary;

    char statusText[64];
    snprintf(statusText, sizeof(statusText), "Karakter: %zu | Konum: %d",
             content.length(), cursorPos);
    Fonts.drawText(cr, statusText, 10, h - 18, statusStyle);

    int mx, my;
    SDL_GetMouseState(&mx, &my);
    drawCursor(cr, mx, my);

    window.endFrame();
  }

  SDL_StopTextInput();

  return 0;
}
