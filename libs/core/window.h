#ifndef LUI_WINDOW_H
#define LUI_WINDOW_H

#include <SDL2/SDL.h>
#include <cairo/cairo.h>
#include <functional>
#include <string>


namespace LUI {

struct WindowConfig {
  int width = 1280;
  int height = 800;
  std::string title = "LumanovOS";
  bool resizable = true;
  bool fullscreen = false;
  bool borderless = false;
  bool vsync = true;
};

class Window {
public:
  Window();
  ~Window();

  bool create(const WindowConfig &config);
  void destroy();

  // Main loop
  bool isOpen() const { return !shouldClose; }
  void close() { shouldClose = true; }

  // Frame management
  void beginFrame();
  void endFrame();

  // Getters
  SDL_Window *getSDLWindow() { return window; }
  SDL_Renderer *getRenderer() { return renderer; }
  cairo_t *getCairo() { return cairo; }
  cairo_surface_t *getSurface() { return surface; }

  int getWidth() const { return width; }
  int getHeight() const { return height; }

  // Events
  void pollEvents();
  bool handleEvent(SDL_Event &event);

  // Callbacks
  std::function<void(int, int)> onResize;
  std::function<void()> onClose;

private:
  SDL_Window *window = nullptr;
  SDL_Renderer *renderer = nullptr;
  SDL_Texture *texture = nullptr;
  cairo_surface_t *surface = nullptr;
  cairo_t *cairo = nullptr;

  int width = 0;
  int height = 0;
  bool shouldClose = false;

  void recreateSurface();
};

} // namespace LUI

#endif // LUI_WINDOW_H
