#include "window.h"
#include <iostream>

namespace LUI {

Window::Window() {}

Window::~Window() { destroy(); }

bool Window::create(const WindowConfig &config) {
  // Initialize SDL
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) < 0) {
    std::cerr << "SDL Init Error: " << SDL_GetError() << std::endl;
    return false;
  }

  // Window flags
  Uint32 flags = SDL_WINDOW_SHOWN;
  if (config.resizable)
    flags |= SDL_WINDOW_RESIZABLE;
  if (config.fullscreen)
    flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
  if (config.borderless)
    flags |= SDL_WINDOW_BORDERLESS;

  // Create window
  window = SDL_CreateWindow(config.title.c_str(), SDL_WINDOWPOS_CENTERED,
                            SDL_WINDOWPOS_CENTERED, config.width, config.height,
                            flags);

  if (!window) {
    std::cerr << "Window Creation Error: " << SDL_GetError() << std::endl;
    return false;
  }

  // Create renderer
  Uint32 rendererFlags = SDL_RENDERER_ACCELERATED;
  if (config.vsync)
    rendererFlags |= SDL_RENDERER_PRESENTVSYNC;

  renderer = SDL_CreateRenderer(window, -1, rendererFlags);
  if (!renderer) {
    std::cerr << "Renderer Creation Error: " << SDL_GetError() << std::endl;
    return false;
  }

  width = config.width;
  height = config.height;

  recreateSurface();

  return true;
}

void Window::destroy() {
  if (cairo) {
    cairo_destroy(cairo);
    cairo = nullptr;
  }
  if (surface) {
    cairo_surface_destroy(surface);
    surface = nullptr;
  }
  if (texture) {
    SDL_DestroyTexture(texture);
    texture = nullptr;
  }
  if (renderer) {
    SDL_DestroyRenderer(renderer);
    renderer = nullptr;
  }
  if (window) {
    SDL_DestroyWindow(window);
    window = nullptr;
  }
  SDL_Quit();
}

void Window::recreateSurface() {
  // Cleanup old resources
  if (cairo) {
    cairo_destroy(cairo);
    cairo = nullptr;
  }
  if (surface) {
    cairo_surface_destroy(surface);
    surface = nullptr;
  }
  if (texture) {
    SDL_DestroyTexture(texture);
    texture = nullptr;
  }

  // Create new texture
  texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
                              SDL_TEXTUREACCESS_STREAMING, width, height);

  // Create Cairo surface
  surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
  cairo = cairo_create(surface);

  // Enable anti-aliasing
  cairo_set_antialias(cairo, CAIRO_ANTIALIAS_BEST);
}

void Window::beginFrame() {
  // Clear Cairo surface
  cairo_set_source_rgba(cairo, 0, 0, 0, 1);
  cairo_paint(cairo);
}

void Window::endFrame() {
  // Flush Cairo drawing
  cairo_surface_flush(surface);

  // Get Cairo surface data
  unsigned char *data = cairo_image_surface_get_data(surface);
  int stride = cairo_image_surface_get_stride(surface);

  // Update SDL texture with Cairo data
  SDL_UpdateTexture(texture, nullptr, data, stride);

  // Clear and render
  SDL_RenderClear(renderer);
  SDL_RenderCopy(renderer, texture, nullptr, nullptr);
  SDL_RenderPresent(renderer);
}

void Window::pollEvents() {
  SDL_Event event;
  while (SDL_PollEvent(&event)) {
    handleEvent(event);
  }
}

bool Window::handleEvent(SDL_Event &event) {
  switch (event.type) {
  case SDL_QUIT:
    shouldClose = true;
    if (onClose)
      onClose();
    return true;

  case SDL_WINDOWEVENT:
    if (event.window.event == SDL_WINDOWEVENT_RESIZED) {
      width = event.window.data1;
      height = event.window.data2;
      recreateSurface();
      if (onResize)
        onResize(width, height);
    }
    return true;

  default:
    return false;
  }
}

} // namespace LUI
