#ifndef LUI_FONT_MANAGER_H
#define LUI_FONT_MANAGER_H

#include "../core/renderer.h"
#include <cairo/cairo.h>
#include <map>
#include <pango/pangocairo.h>
#include <string>


namespace LUI {

enum class FontWeight {
  Thin = 100,
  ExtraLight = 200,
  Light = 300,
  Normal = 400,
  Medium = 500,
  SemiBold = 600,
  Bold = 700,
  ExtraBold = 800,
  Black = 900
};

enum class FontStyle { Normal, Italic, Oblique };

enum class TextAlign { Left, Center, Right };

enum class TextVAlign { Top, Middle, Bottom };

struct TextStyle {
  std::string fontFamily = "Sans";
  double fontSize = 14.0;
  FontWeight weight = FontWeight::Normal;
  FontStyle style = FontStyle::Normal;
  Color color = Color(1, 1, 1);
  TextAlign align = TextAlign::Left;
  TextVAlign valign = TextVAlign::Top;
  bool ellipsize = false;
  double maxWidth = -1;
  double lineHeight = 1.2;
  bool underline = false;
  bool strikethrough = false;
};

struct TextMetrics {
  double width;
  double height;
  double ascent;
  double descent;
};

class FontManager {
public:
  static FontManager &instance();

  ~FontManager();

  // Initialize with a Cairo context
  void init(cairo_t *cr);

  // Font loading
  bool loadFont(const std::string &name, const std::string &path);
  void setDefaultFont(const std::string &fontFamily);

  // Text rendering
  void drawText(cairo_t *cr, const std::string &text, double x, double y,
                const TextStyle &style = TextStyle());
  void drawTextInRect(cairo_t *cr, const std::string &text, const Rect &rect,
                      const TextStyle &style = TextStyle());

  // Text measurement
  TextMetrics measureText(cairo_t *cr, const std::string &text,
                          const TextStyle &style = TextStyle());

  // Convenience functions
  void drawText(cairo_t *cr, const std::string &text, double x, double y,
                const std::string &fontFamily, double fontSize,
                const Color &color);

private:
  FontManager();
  FontManager(const FontManager &) = delete;
  FontManager &operator=(const FontManager &) = delete;

  PangoFontDescription *createFontDescription(const TextStyle &style);
  PangoLayout *createLayout(cairo_t *cr, const std::string &text,
                            const TextStyle &style);

  std::string defaultFont = "Sans";
  std::map<std::string, PangoFontDescription *> fontCache;
  PangoContext *pangoContext = nullptr;
};

// Convenience macro
#define Fonts LUI::FontManager::instance()

} // namespace LUI

#endif // LUI_FONT_MANAGER_H
