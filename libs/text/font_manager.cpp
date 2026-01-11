#include "font_manager.h"
#include <fontconfig/fontconfig.h>
#include <iostream>


namespace LUI {

FontManager &FontManager::instance() {
  static FontManager instance;
  return instance;
}

FontManager::FontManager() {
  // Initialize Fontconfig
  FcInit();
}

FontManager::~FontManager() {
  // Clean up font cache
  for (auto &pair : fontCache) {
    pango_font_description_free(pair.second);
  }
  fontCache.clear();

  if (pangoContext) {
    g_object_unref(pangoContext);
  }
}

void FontManager::init(cairo_t *cr) {
  if (pangoContext) {
    g_object_unref(pangoContext);
  }
  pangoContext = pango_cairo_create_context(cr);
}

bool FontManager::loadFont(const std::string &name, const std::string &path) {
  // Add font file to Fontconfig
  FcConfig *config = FcConfigGetCurrent();

  if (!FcConfigAppFontAddFile(config, (const FcChar8 *)path.c_str())) {
    std::cerr << "Failed to load font: " << path << std::endl;
    return false;
  }

  return true;
}

void FontManager::setDefaultFont(const std::string &fontFamily) {
  defaultFont = fontFamily;
}

PangoFontDescription *
FontManager::createFontDescription(const TextStyle &style) {
  std::string fontFamily =
      style.fontFamily.empty() ? defaultFont : style.fontFamily;

  // Create cache key
  std::string key = fontFamily + "_" + std::to_string((int)style.fontSize) +
                    "_" + std::to_string((int)style.weight) + "_" +
                    std::to_string((int)style.style);

  auto it = fontCache.find(key);
  if (it != fontCache.end()) {
    return pango_font_description_copy(it->second);
  }

  PangoFontDescription *desc = pango_font_description_new();
  pango_font_description_set_family(desc, fontFamily.c_str());
  pango_font_description_set_size(desc, (int)(style.fontSize * PANGO_SCALE));
  pango_font_description_set_weight(desc, (PangoWeight)style.weight);

  switch (style.style) {
  case FontStyle::Italic:
    pango_font_description_set_style(desc, PANGO_STYLE_ITALIC);
    break;
  case FontStyle::Oblique:
    pango_font_description_set_style(desc, PANGO_STYLE_OBLIQUE);
    break;
  default:
    pango_font_description_set_style(desc, PANGO_STYLE_NORMAL);
    break;
  }

  fontCache[key] = pango_font_description_copy(desc);
  return desc;
}

PangoLayout *FontManager::createLayout(cairo_t *cr, const std::string &text,
                                       const TextStyle &style) {
  PangoLayout *layout = pango_cairo_create_layout(cr);

  // Set font
  PangoFontDescription *desc = createFontDescription(style);
  pango_layout_set_font_description(layout, desc);
  pango_font_description_free(desc);

  // Set text
  pango_layout_set_text(layout, text.c_str(), -1);

  // Set width constraint for wrapping/ellipsis
  if (style.maxWidth > 0) {
    pango_layout_set_width(layout, (int)(style.maxWidth * PANGO_SCALE));

    if (style.ellipsize) {
      pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    }
  }

  // Set alignment
  switch (style.align) {
  case TextAlign::Center:
    pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
    break;
  case TextAlign::Right:
    pango_layout_set_alignment(layout, PANGO_ALIGN_RIGHT);
    break;
  default:
    pango_layout_set_alignment(layout, PANGO_ALIGN_LEFT);
    break;
  }

  // Set attributes for underline/strikethrough
  if (style.underline || style.strikethrough) {
    PangoAttrList *attrs = pango_attr_list_new();

    if (style.underline) {
      pango_attr_list_insert(attrs,
                             pango_attr_underline_new(PANGO_UNDERLINE_SINGLE));
    }
    if (style.strikethrough) {
      pango_attr_list_insert(attrs, pango_attr_strikethrough_new(TRUE));
    }

    pango_layout_set_attributes(layout, attrs);
    pango_attr_list_unref(attrs);
  }

  return layout;
}

void FontManager::drawText(cairo_t *cr, const std::string &text, double x,
                           double y, const TextStyle &style) {
  PangoLayout *layout = createLayout(cr, text, style);

  // Set color
  Renderer::setColor(cr, style.color);

  // Move to position
  cairo_move_to(cr, x, y);

  // Show layout
  pango_cairo_show_layout(cr, layout);

  g_object_unref(layout);
}

void FontManager::drawTextInRect(cairo_t *cr, const std::string &text,
                                 const Rect &rect, const TextStyle &style) {
  TextStyle modStyle = style;
  modStyle.maxWidth = rect.width;

  PangoLayout *layout = createLayout(cr, text, modStyle);

  // Get text dimensions
  int layoutWidth, layoutHeight;
  pango_layout_get_pixel_size(layout, &layoutWidth, &layoutHeight);

  // Calculate position based on alignment
  double x = rect.x;
  double y = rect.y;

  switch (style.align) {
  case TextAlign::Center:
    x = rect.x + (rect.width - layoutWidth) / 2;
    break;
  case TextAlign::Right:
    x = rect.x + rect.width - layoutWidth;
    break;
  default:
    break;
  }

  switch (style.valign) {
  case TextVAlign::Middle:
    y = rect.y + (rect.height - layoutHeight) / 2;
    break;
  case TextVAlign::Bottom:
    y = rect.y + rect.height - layoutHeight;
    break;
  default:
    break;
  }

  // Set color and draw
  Renderer::setColor(cr, style.color);
  cairo_move_to(cr, x, y);
  pango_cairo_show_layout(cr, layout);

  g_object_unref(layout);
}

TextMetrics FontManager::measureText(cairo_t *cr, const std::string &text,
                                     const TextStyle &style) {
  PangoLayout *layout = createLayout(cr, text, style);

  int width, height;
  pango_layout_get_pixel_size(layout, &width, &height);

  PangoFontMetrics *metrics = nullptr;
  PangoContext *context = pango_layout_get_context(layout);
  PangoFontDescription *desc = createFontDescription(style);

  metrics = pango_context_get_metrics(context, desc, nullptr);

  TextMetrics result;
  result.width = width;
  result.height = height;
  result.ascent = pango_font_metrics_get_ascent(metrics) / (double)PANGO_SCALE;
  result.descent =
      pango_font_metrics_get_descent(metrics) / (double)PANGO_SCALE;

  pango_font_metrics_unref(metrics);
  pango_font_description_free(desc);
  g_object_unref(layout);

  return result;
}

void FontManager::drawText(cairo_t *cr, const std::string &text, double x,
                           double y, const std::string &fontFamily,
                           double fontSize, const Color &color) {
  TextStyle style;
  style.fontFamily = fontFamily;
  style.fontSize = fontSize;
  style.color = color;
  drawText(cr, text, x, y, style);
}

} // namespace LUI
