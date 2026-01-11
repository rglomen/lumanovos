#ifndef LUI_CAIRO_UTILS_H
#define LUI_CAIRO_UTILS_H

#include "../core/renderer.h"
#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <cairo/cairo.h>
#include <librsvg/rsvg.h>
#include <string>


namespace LUI {

class Image {
public:
  Image() = default;
  ~Image();

  bool loadFromFile(const std::string &path);
  bool loadFromSVG(const std::string &path, int width = -1, int height = -1);
  bool loadFromSurface(SDL_Surface *sdlSurface);
  void unload();

  void draw(cairo_t *cr, double x, double y, double alpha = 1.0);
  void draw(cairo_t *cr, const Rect &destRect, double alpha = 1.0);
  void drawScaled(cairo_t *cr, const Rect &destRect, bool keepAspect = true,
                  double alpha = 1.0);

  int getWidth() const { return width; }
  int getHeight() const { return height; }
  bool isLoaded() const { return surface != nullptr; }

private:
  cairo_surface_t *surface = nullptr;
  int width = 0;
  int height = 0;
};

// Utility functions
namespace CairoUtils {
// Surface creation
cairo_surface_t *createSurface(int width, int height);

// SDL surface conversion
cairo_surface_t *sdlSurfaceToCairo(SDL_Surface *sdlSurface);

// Image loading
cairo_surface_t *loadImage(const std::string &path);
cairo_surface_t *loadSVG(const std::string &path, int width = -1,
                         int height = -1);

// Drawing helpers
void drawImage(cairo_t *cr, cairo_surface_t *image, double x, double y,
               double alpha = 1.0);
void drawImageScaled(cairo_t *cr, cairo_surface_t *image, const Rect &dest,
                     bool keepAspect = true, double alpha = 1.0);
} // namespace CairoUtils

} // namespace LUI

#endif // LUI_CAIRO_UTILS_H
