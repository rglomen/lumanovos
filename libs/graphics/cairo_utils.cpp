#include "cairo_utils.h"
#include <algorithm>
#include <iostream>


namespace LUI {

Image::~Image() { unload(); }

bool Image::loadFromFile(const std::string &path) {
  unload();

  // Try loading with SDL2_image first (PNG, JPG, etc.)
  SDL_Surface *sdlSurface = IMG_Load(path.c_str());
  if (sdlSurface) {
    return loadFromSurface(sdlSurface);
  }

  // Try Cairo's built-in PNG loader
  surface = cairo_image_surface_create_from_png(path.c_str());
  if (cairo_surface_status(surface) == CAIRO_STATUS_SUCCESS) {
    width = cairo_image_surface_get_width(surface);
    height = cairo_image_surface_get_height(surface);
    return true;
  }

  cairo_surface_destroy(surface);
  surface = nullptr;
  return false;
}

bool Image::loadFromSVG(const std::string &path, int targetWidth,
                        int targetHeight) {
  unload();

  GError *error = nullptr;
  RsvgHandle *handle = rsvg_handle_new_from_file(path.c_str(), &error);

  if (!handle) {
    if (error) {
      std::cerr << "SVG load error: " << error->message << std::endl;
      g_error_free(error);
    }
    return false;
  }

  // Get SVG dimensions
  gdouble svgWidth, svgHeight;
  rsvg_handle_get_intrinsic_size_in_pixels(handle, &svgWidth, &svgHeight);

  // Use target size if specified
  if (targetWidth <= 0)
    targetWidth = (int)svgWidth;
  if (targetHeight <= 0)
    targetHeight = (int)svgHeight;

  width = targetWidth;
  height = targetHeight;

  // Create Cairo surface
  surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
  cairo_t *cr = cairo_create(surface);

  // Scale to fit
  double scaleX = (double)width / svgWidth;
  double scaleY = (double)height / svgHeight;
  cairo_scale(cr, scaleX, scaleY);

  // Render SVG
  RsvgRectangle viewport = {0, 0, svgWidth, svgHeight};
  rsvg_handle_render_document(handle, cr, &viewport, nullptr);

  cairo_destroy(cr);
  g_object_unref(handle);

  return true;
}

bool Image::loadFromSurface(SDL_Surface *sdlSurface) {
  unload();

  if (!sdlSurface)
    return false;

  // Convert to ARGB32 format
  SDL_Surface *converted =
      SDL_ConvertSurfaceFormat(sdlSurface, SDL_PIXELFORMAT_ARGB8888, 0);
  SDL_FreeSurface(sdlSurface);

  if (!converted)
    return false;

  width = converted->w;
  height = converted->h;

  // Create Cairo surface from SDL data
  surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);

  // Copy pixel data
  unsigned char *cairoData = cairo_image_surface_get_data(surface);
  int cairoStride = cairo_image_surface_get_stride(surface);
  unsigned char *sdlData = (unsigned char *)converted->pixels;
  int sdlPitch = converted->pitch;

  for (int y = 0; y < height; y++) {
    memcpy(cairoData + y * cairoStride, sdlData + y * sdlPitch, width * 4);
  }

  cairo_surface_mark_dirty(surface);
  SDL_FreeSurface(converted);

  return true;
}

void Image::unload() {
  if (surface) {
    cairo_surface_destroy(surface);
    surface = nullptr;
  }
  width = 0;
  height = 0;
}

void Image::draw(cairo_t *cr, double x, double y, double alpha) {
  if (!surface)
    return;

  cairo_save(cr);
  cairo_set_source_surface(cr, surface, x, y);
  if (alpha < 1.0) {
    cairo_paint_with_alpha(cr, alpha);
  } else {
    cairo_paint(cr);
  }
  cairo_restore(cr);
}

void Image::draw(cairo_t *cr, const Rect &destRect, double alpha) {
  drawScaled(cr, destRect, false, alpha);
}

void Image::drawScaled(cairo_t *cr, const Rect &destRect, bool keepAspect,
                       double alpha) {
  if (!surface)
    return;

  double scaleX = destRect.width / width;
  double scaleY = destRect.height / height;

  if (keepAspect) {
    double scale = std::min(scaleX, scaleY);
    scaleX = scaleY = scale;
  }

  double drawX = destRect.x + (destRect.width - width * scaleX) / 2;
  double drawY = destRect.y + (destRect.height - height * scaleY) / 2;

  cairo_save(cr);
  cairo_translate(cr, drawX, drawY);
  cairo_scale(cr, scaleX, scaleY);
  cairo_set_source_surface(cr, surface, 0, 0);

  if (alpha < 1.0) {
    cairo_paint_with_alpha(cr, alpha);
  } else {
    cairo_paint(cr);
  }
  cairo_restore(cr);
}

// CairoUtils namespace functions
namespace CairoUtils {

cairo_surface_t *createSurface(int width, int height) {
  return cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
}

cairo_surface_t *sdlSurfaceToCairo(SDL_Surface *sdlSurface) {
  if (!sdlSurface)
    return nullptr;

  SDL_Surface *converted =
      SDL_ConvertSurfaceFormat(sdlSurface, SDL_PIXELFORMAT_ARGB8888, 0);
  if (!converted)
    return nullptr;

  cairo_surface_t *surface = cairo_image_surface_create(
      CAIRO_FORMAT_ARGB32, converted->w, converted->h);

  unsigned char *cairoData = cairo_image_surface_get_data(surface);
  int cairoStride = cairo_image_surface_get_stride(surface);
  unsigned char *sdlData = (unsigned char *)converted->pixels;
  int sdlPitch = converted->pitch;

  for (int y = 0; y < converted->h; y++) {
    memcpy(cairoData + y * cairoStride, sdlData + y * sdlPitch,
           converted->w * 4);
  }

  cairo_surface_mark_dirty(surface);
  SDL_FreeSurface(converted);

  return surface;
}

cairo_surface_t *loadImage(const std::string &path) {
  SDL_Surface *sdlSurface = IMG_Load(path.c_str());
  if (sdlSurface) {
    cairo_surface_t *result = sdlSurfaceToCairo(sdlSurface);
    SDL_FreeSurface(sdlSurface);
    return result;
  }

  return cairo_image_surface_create_from_png(path.c_str());
}

cairo_surface_t *loadSVG(const std::string &path, int targetWidth,
                         int targetHeight) {
  GError *error = nullptr;
  RsvgHandle *handle = rsvg_handle_new_from_file(path.c_str(), &error);

  if (!handle) {
    if (error)
      g_error_free(error);
    return nullptr;
  }

  gdouble svgWidth, svgHeight;
  rsvg_handle_get_intrinsic_size_in_pixels(handle, &svgWidth, &svgHeight);

  if (targetWidth <= 0)
    targetWidth = (int)svgWidth;
  if (targetHeight <= 0)
    targetHeight = (int)svgHeight;

  cairo_surface_t *surface = cairo_image_surface_create(
      CAIRO_FORMAT_ARGB32, targetWidth, targetHeight);
  cairo_t *cr = cairo_create(surface);

  double scaleX = (double)targetWidth / svgWidth;
  double scaleY = (double)targetHeight / svgHeight;
  cairo_scale(cr, scaleX, scaleY);

  RsvgRectangle viewport = {0, 0, svgWidth, svgHeight};
  rsvg_handle_render_document(handle, cr, &viewport, nullptr);

  cairo_destroy(cr);
  g_object_unref(handle);

  return surface;
}

void drawImage(cairo_t *cr, cairo_surface_t *image, double x, double y,
               double alpha) {
  if (!image)
    return;

  cairo_save(cr);
  cairo_set_source_surface(cr, image, x, y);
  if (alpha < 1.0) {
    cairo_paint_with_alpha(cr, alpha);
  } else {
    cairo_paint(cr);
  }
  cairo_restore(cr);
}

void drawImageScaled(cairo_t *cr, cairo_surface_t *image, const Rect &dest,
                     bool keepAspect, double alpha) {
  if (!image)
    return;

  int imgWidth = cairo_image_surface_get_width(image);
  int imgHeight = cairo_image_surface_get_height(image);

  double scaleX = dest.width / imgWidth;
  double scaleY = dest.height / imgHeight;

  if (keepAspect) {
    double scale = std::min(scaleX, scaleY);
    scaleX = scaleY = scale;
  }

  double drawX = dest.x + (dest.width - imgWidth * scaleX) / 2;
  double drawY = dest.y + (dest.height - imgHeight * scaleY) / 2;

  cairo_save(cr);
  cairo_translate(cr, drawX, drawY);
  cairo_scale(cr, scaleX, scaleY);
  cairo_set_source_surface(cr, image, 0, 0);

  if (alpha < 1.0) {
    cairo_paint_with_alpha(cr, alpha);
  } else {
    cairo_paint(cr);
  }
  cairo_restore(cr);
}

} // namespace CairoUtils

} // namespace LUI
