#ifndef LUI_RENDERER_H
#define LUI_RENDERER_H

#include <cairo/cairo.h>
#include <string>

namespace LUI {

struct Color {
  double r, g, b, a;

  Color() : r(0), g(0), b(0), a(1) {}
  Color(double r, double g, double b, double a = 1.0)
      : r(r), g(g), b(b), a(a) {}
  Color(unsigned char r, unsigned char g, unsigned char b,
        unsigned char a = 255)
      : r(r / 255.0), g(g / 255.0), b(b / 255.0), a(a / 255.0) {}

  // Hex color (0xRRGGBB or 0xRRGGBBAA)
  static Color fromHex(unsigned int hex, bool hasAlpha = false);

  Color withAlpha(double alpha) const { return Color(r, g, b, alpha); }

  Color lighter(double amount = 0.1) const;
  Color darker(double amount = 0.1) const;

  static Color lerp(const Color &a, const Color &b, double t);
};

struct Rect {
  double x, y, width, height;

  Rect() : x(0), y(0), width(0), height(0) {}
  Rect(double x, double y, double w, double h)
      : x(x), y(y), width(w), height(h) {}

  bool contains(double px, double py) const {
    return px >= x && px < x + width && py >= y && py < y + height;
  }

  Rect inset(double amount) const {
    return Rect(x + amount, y + amount, width - 2 * amount,
                height - 2 * amount);
  }

  Rect offset(double dx, double dy) const {
    return Rect(x + dx, y + dy, width, height);
  }

  double right() const { return x + width; }
  double bottom() const { return y + height; }
  double centerX() const { return x + width / 2; }
  double centerY() const { return y + height / 2; }
};

// Renderer utility functions
class Renderer {
public:
  static void setColor(cairo_t *cr, const Color &color);

  // Rectangle drawing
  static void fillRect(cairo_t *cr, const Rect &rect, const Color &color);
  static void strokeRect(cairo_t *cr, const Rect &rect, const Color &color,
                         double lineWidth = 1.0);

  // Rounded rectangle
  static void fillRoundedRect(cairo_t *cr, const Rect &rect, double radius,
                              const Color &color);
  static void strokeRoundedRect(cairo_t *cr, const Rect &rect, double radius,
                                const Color &color, double lineWidth = 1.0);

  // Circle
  static void fillCircle(cairo_t *cr, double cx, double cy, double radius,
                         const Color &color);
  static void strokeCircle(cairo_t *cr, double cx, double cy, double radius,
                           const Color &color, double lineWidth = 1.0);

  // Line
  static void drawLine(cairo_t *cr, double x1, double y1, double x2, double y2,
                       const Color &color, double lineWidth = 1.0);

  // Gradient
  static void fillRectGradientV(cairo_t *cr, const Rect &rect, const Color &top,
                                const Color &bottom);
  static void fillRoundedRectGradientV(cairo_t *cr, const Rect &rect,
                                       double radius, const Color &top,
                                       const Color &bottom);

  // Shadow
  static void drawShadow(cairo_t *cr, const Rect &rect, double radius,
                         double blur, double offsetX, double offsetY,
                         const Color &color);

  // Clip
  static void pushClip(cairo_t *cr, const Rect &rect);
  static void popClip(cairo_t *cr);

private:
  static void roundedRectPath(cairo_t *cr, const Rect &rect, double radius);
};

} // namespace LUI

#endif // LUI_RENDERER_H
