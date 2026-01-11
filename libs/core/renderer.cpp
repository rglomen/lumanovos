#include "renderer.h"
#include <algorithm>
#include <cmath>


namespace LUI {

Color Color::fromHex(unsigned int hex, bool hasAlpha) {
  if (hasAlpha) {
    return Color(((hex >> 24) & 0xFF) / 255.0, ((hex >> 16) & 0xFF) / 255.0,
                 ((hex >> 8) & 0xFF) / 255.0, (hex & 0xFF) / 255.0);
  } else {
    return Color(((hex >> 16) & 0xFF) / 255.0, ((hex >> 8) & 0xFF) / 255.0,
                 (hex & 0xFF) / 255.0, 1.0);
  }
}

Color Color::lighter(double amount) const {
  return Color(std::min(1.0, r + amount), std::min(1.0, g + amount),
               std::min(1.0, b + amount), a);
}

Color Color::darker(double amount) const {
  return Color(std::max(0.0, r - amount), std::max(0.0, g - amount),
               std::max(0.0, b - amount), a);
}

Color Color::lerp(const Color &a, const Color &b, double t) {
  return Color(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t,
               a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t);
}

void Renderer::setColor(cairo_t *cr, const Color &color) {
  cairo_set_source_rgba(cr, color.r, color.g, color.b, color.a);
}

void Renderer::roundedRectPath(cairo_t *cr, const Rect &rect, double radius) {
  double x = rect.x;
  double y = rect.y;
  double w = rect.width;
  double h = rect.height;

  // Limit radius
  radius = std::min(radius, std::min(w, h) / 2.0);

  cairo_new_path(cr);
  cairo_arc(cr, x + w - radius, y + radius, radius, -M_PI / 2, 0);
  cairo_arc(cr, x + w - radius, y + h - radius, radius, 0, M_PI / 2);
  cairo_arc(cr, x + radius, y + h - radius, radius, M_PI / 2, M_PI);
  cairo_arc(cr, x + radius, y + radius, radius, M_PI, 3 * M_PI / 2);
  cairo_close_path(cr);
}

void Renderer::fillRect(cairo_t *cr, const Rect &rect, const Color &color) {
  setColor(cr, color);
  cairo_rectangle(cr, rect.x, rect.y, rect.width, rect.height);
  cairo_fill(cr);
}

void Renderer::strokeRect(cairo_t *cr, const Rect &rect, const Color &color,
                          double lineWidth) {
  setColor(cr, color);
  cairo_set_line_width(cr, lineWidth);
  cairo_rectangle(cr, rect.x + lineWidth / 2, rect.y + lineWidth / 2,
                  rect.width - lineWidth, rect.height - lineWidth);
  cairo_stroke(cr);
}

void Renderer::fillRoundedRect(cairo_t *cr, const Rect &rect, double radius,
                               const Color &color) {
  setColor(cr, color);
  roundedRectPath(cr, rect, radius);
  cairo_fill(cr);
}

void Renderer::strokeRoundedRect(cairo_t *cr, const Rect &rect, double radius,
                                 const Color &color, double lineWidth) {
  setColor(cr, color);
  cairo_set_line_width(cr, lineWidth);
  Rect insetRect = rect.inset(lineWidth / 2);
  roundedRectPath(cr, insetRect, radius);
  cairo_stroke(cr);
}

void Renderer::fillCircle(cairo_t *cr, double cx, double cy, double radius,
                          const Color &color) {
  setColor(cr, color);
  cairo_arc(cr, cx, cy, radius, 0, 2 * M_PI);
  cairo_fill(cr);
}

void Renderer::strokeCircle(cairo_t *cr, double cx, double cy, double radius,
                            const Color &color, double lineWidth) {
  setColor(cr, color);
  cairo_set_line_width(cr, lineWidth);
  cairo_arc(cr, cx, cy, radius - lineWidth / 2, 0, 2 * M_PI);
  cairo_stroke(cr);
}

void Renderer::drawLine(cairo_t *cr, double x1, double y1, double x2, double y2,
                        const Color &color, double lineWidth) {
  setColor(cr, color);
  cairo_set_line_width(cr, lineWidth);
  cairo_move_to(cr, x1, y1);
  cairo_line_to(cr, x2, y2);
  cairo_stroke(cr);
}

void Renderer::fillRectGradientV(cairo_t *cr, const Rect &rect,
                                 const Color &top, const Color &bottom) {
  cairo_pattern_t *pattern =
      cairo_pattern_create_linear(rect.x, rect.y, rect.x, rect.y + rect.height);
  cairo_pattern_add_color_stop_rgba(pattern, 0, top.r, top.g, top.b, top.a);
  cairo_pattern_add_color_stop_rgba(pattern, 1, bottom.r, bottom.g, bottom.b,
                                    bottom.a);

  cairo_rectangle(cr, rect.x, rect.y, rect.width, rect.height);
  cairo_set_source(cr, pattern);
  cairo_fill(cr);

  cairo_pattern_destroy(pattern);
}

void Renderer::fillRoundedRectGradientV(cairo_t *cr, const Rect &rect,
                                        double radius, const Color &top,
                                        const Color &bottom) {
  cairo_pattern_t *pattern =
      cairo_pattern_create_linear(rect.x, rect.y, rect.x, rect.y + rect.height);
  cairo_pattern_add_color_stop_rgba(pattern, 0, top.r, top.g, top.b, top.a);
  cairo_pattern_add_color_stop_rgba(pattern, 1, bottom.r, bottom.g, bottom.b,
                                    bottom.a);

  roundedRectPath(cr, rect, radius);
  cairo_set_source(cr, pattern);
  cairo_fill(cr);

  cairo_pattern_destroy(pattern);
}

void Renderer::drawShadow(cairo_t *cr, const Rect &rect, double radius,
                          double blur, double offsetX, double offsetY,
                          const Color &color) {
  // Simple shadow approximation with multiple layers
  int layers = (int)(blur / 2);
  if (layers < 1)
    layers = 1;

  for (int i = layers; i > 0; i--) {
    double alpha = color.a * (1.0 - (double)i / (layers + 1)) / layers;
    double expand = (double)i * blur / layers;

    Rect shadowRect = {rect.x + offsetX - expand / 2,
                       rect.y + offsetY - expand / 2, rect.width + expand,
                       rect.height + expand};

    fillRoundedRect(cr, shadowRect, radius + expand / 2,
                    Color(color.r, color.g, color.b, alpha));
  }
}

void Renderer::pushClip(cairo_t *cr, const Rect &rect) {
  cairo_save(cr);
  cairo_rectangle(cr, rect.x, rect.y, rect.width, rect.height);
  cairo_clip(cr);
}

void Renderer::popClip(cairo_t *cr) { cairo_restore(cr); }

} // namespace LUI
