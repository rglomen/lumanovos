#include "text_layout.h"
#include <algorithm>

namespace LUI {

TextLayout::TextLayout() {}

TextLayout::~TextLayout() {
  if (pangoLayout) {
    g_object_unref(pangoLayout);
  }
}

void TextLayout::setText(const std::string &newText) {
  if (text != newText) {
    text = newText;
    invalidate();
  }
}

void TextLayout::setStyle(const TextStyle &style) {
  baseStyle = style;
  invalidate();
}

void TextLayout::addSpan(const TextSpan &span) {
  spans.push_back(span);
  invalidate();
}

void TextLayout::clearSpans() {
  spans.clear();
  invalidate();
}

void TextLayout::setWidth(double width) {
  if (layoutWidth != width) {
    layoutWidth = width;
    invalidate();
  }
}

void TextLayout::setHeight(double height) { layoutHeight = height; }

void TextLayout::setWrap(bool wrap) {
  if (wrapEnabled != wrap) {
    wrapEnabled = wrap;
    invalidate();
  }
}

void TextLayout::layout(cairo_t *cr) {
  if (!dirty && pangoLayout)
    return;

  if (pangoLayout) {
    g_object_unref(pangoLayout);
  }

  pangoLayout = pango_cairo_create_layout(cr);

  // Set font
  PangoFontDescription *desc = pango_font_description_new();
  pango_font_description_set_family(desc, baseStyle.fontFamily.c_str());
  pango_font_description_set_size(desc,
                                  (int)(baseStyle.fontSize * PANGO_SCALE));
  pango_font_description_set_weight(desc, (PangoWeight)baseStyle.weight);
  pango_layout_set_font_description(pangoLayout, desc);
  pango_font_description_free(desc);

  // Set text
  pango_layout_set_text(pangoLayout, text.c_str(), -1);

  // Set width
  if (layoutWidth > 0) {
    pango_layout_set_width(pangoLayout, (int)(layoutWidth * PANGO_SCALE));
    pango_layout_set_wrap(pangoLayout,
                          wrapEnabled ? PANGO_WRAP_WORD_CHAR : PANGO_WRAP_CHAR);
  }

  // Apply spans
  applySpans();

  dirty = false;
}

void TextLayout::applySpans() {
  if (spans.empty())
    return;

  PangoAttrList *attrs = pango_attr_list_new();

  for (const auto &span : spans) {
    if (span.style.underline) {
      PangoAttribute *attr = pango_attr_underline_new(PANGO_UNDERLINE_SINGLE);
      attr->start_index = span.start;
      attr->end_index = span.end;
      pango_attr_list_insert(attrs, attr);
    }
    if (span.style.strikethrough) {
      PangoAttribute *attr = pango_attr_strikethrough_new(TRUE);
      attr->start_index = span.start;
      attr->end_index = span.end;
      pango_attr_list_insert(attrs, attr);
    }
    if (span.style.weight != FontWeight::Normal) {
      PangoAttribute *attr =
          pango_attr_weight_new((PangoWeight)span.style.weight);
      attr->start_index = span.start;
      attr->end_index = span.end;
      pango_attr_list_insert(attrs, attr);
    }
  }

  pango_layout_set_attributes(pangoLayout, attrs);
  pango_attr_list_unref(attrs);
}

void TextLayout::draw(cairo_t *cr, double x, double y) {
  layout(cr);

  Renderer::setColor(cr, baseStyle.color);
  cairo_move_to(cr, x, y);
  pango_cairo_show_layout(cr, pangoLayout);
}

void TextLayout::drawWithSelection(cairo_t *cr, double x, double y,
                                   const TextSelection &selection,
                                   const Color &selectionColor) {
  layout(cr);

  if (!selection.empty()) {
    // Draw selection background
    int minIdx = selection.min();
    int maxIdx = selection.max();

    PangoLayoutIter *iter = pango_layout_get_iter(pangoLayout);
    do {
      PangoLayoutRun *run = pango_layout_iter_get_run_readonly(iter);
      if (!run)
        continue;

      int runStart = run->item->offset;
      int runEnd = runStart + run->item->length;

      if (runEnd > minIdx && runStart < maxIdx) {
        PangoRectangle inkRect;
        pango_layout_iter_get_run_extents(iter, &inkRect, nullptr);

        Rect selRect = {x + (double)inkRect.x / PANGO_SCALE,
                        y + (double)inkRect.y / PANGO_SCALE,
                        (double)inkRect.width / PANGO_SCALE,
                        (double)inkRect.height / PANGO_SCALE};

        Renderer::fillRect(cr, selRect, selectionColor);
      }
    } while (pango_layout_iter_next_run(iter));
    pango_layout_iter_free(iter);
  }

  // Draw text
  Renderer::setColor(cr, baseStyle.color);
  cairo_move_to(cr, x, y);
  pango_cairo_show_layout(cr, pangoLayout);
}

void TextLayout::drawCursor(cairo_t *cr, double x, double y, int cursorIndex,
                            const Color &cursorColor) {
  layout(cr);

  PangoRectangle strongPos, weakPos;
  pango_layout_get_cursor_pos(pangoLayout, cursorIndex, &strongPos, &weakPos);

  double cursorX = x + (double)strongPos.x / PANGO_SCALE;
  double cursorY = y + (double)strongPos.y / PANGO_SCALE;
  double cursorHeight = (double)strongPos.height / PANGO_SCALE;

  Renderer::drawLine(cr, cursorX, cursorY, cursorX, cursorY + cursorHeight,
                     cursorColor, 2.0);
}

int TextLayout::getIndexAtPosition(double x, double y) {
  if (!pangoLayout)
    return 0;

  int index, trailing;
  pango_layout_xy_to_index(pangoLayout, (int)(x * PANGO_SCALE),
                           (int)(y * PANGO_SCALE), &index, &trailing);
  return index + trailing;
}

Rect TextLayout::getCursorRect(int index) {
  if (!pangoLayout)
    return {0, 0, 2, 14};

  PangoRectangle strongPos;
  pango_layout_get_cursor_pos(pangoLayout, index, &strongPos, nullptr);

  return {(double)strongPos.x / PANGO_SCALE, (double)strongPos.y / PANGO_SCALE,
          2.0, (double)strongPos.height / PANGO_SCALE};
}

double TextLayout::getWidth() const {
  if (!pangoLayout)
    return 0;
  int width, height;
  pango_layout_get_pixel_size(pangoLayout, &width, &height);
  return width;
}

double TextLayout::getHeight() const {
  if (!pangoLayout)
    return 0;
  int width, height;
  pango_layout_get_pixel_size(pangoLayout, &width, &height);
  return height;
}

int TextLayout::getLineCount() const {
  if (!pangoLayout)
    return 0;
  return pango_layout_get_line_count(pangoLayout);
}

double TextLayout::getLineHeight(int line) const {
  if (!pangoLayout)
    return 0;
  PangoLayoutLine *layoutLine =
      pango_layout_get_line_readonly(pangoLayout, line);
  if (!layoutLine)
    return 0;

  PangoRectangle rect;
  pango_layout_line_get_pixel_extents(layoutLine, nullptr, &rect);
  return rect.height;
}

int TextLayout::moveLeft(int index) {
  if (index <= 0)
    return 0;
  // Move back one UTF-8 character
  const char *str = text.c_str();
  int newIndex = index - 1;
  while (newIndex > 0 && (str[newIndex] & 0xC0) == 0x80) {
    newIndex--;
  }
  return newIndex;
}

int TextLayout::moveRight(int index) {
  if (index >= (int)text.length())
    return text.length();
  // Move forward one UTF-8 character
  const char *str = text.c_str();
  int newIndex = index + 1;
  while (newIndex < (int)text.length() && (str[newIndex] & 0xC0) == 0x80) {
    newIndex++;
  }
  return newIndex;
}

int TextLayout::moveUp(int index) {
  if (!pangoLayout)
    return index;

  int line, xPos;
  pango_layout_index_to_line_x(pangoLayout, index, FALSE, &line, &xPos);

  if (line <= 0)
    return 0;

  int newIndex, trailing;
  PangoLayoutLine *prevLine =
      pango_layout_get_line_readonly(pangoLayout, line - 1);
  pango_layout_line_x_to_index(prevLine, xPos, &newIndex, &trailing);
  return newIndex + trailing;
}

int TextLayout::moveDown(int index) {
  if (!pangoLayout)
    return index;

  int line, xPos;
  pango_layout_index_to_line_x(pangoLayout, index, FALSE, &line, &xPos);

  if (line >= pango_layout_get_line_count(pangoLayout) - 1) {
    return text.length();
  }

  int newIndex, trailing;
  PangoLayoutLine *nextLine =
      pango_layout_get_line_readonly(pangoLayout, line + 1);
  pango_layout_line_x_to_index(nextLine, xPos, &newIndex, &trailing);
  return newIndex + trailing;
}

int TextLayout::moveToLineStart(int index) {
  if (!pangoLayout)
    return 0;

  int line, xPos;
  pango_layout_index_to_line_x(pangoLayout, index, FALSE, &line, &xPos);

  PangoLayoutLine *layoutLine =
      pango_layout_get_line_readonly(pangoLayout, line);
  return layoutLine ? layoutLine->start_index : 0;
}

int TextLayout::moveToLineEnd(int index) {
  if (!pangoLayout)
    return text.length();

  int line, xPos;
  pango_layout_index_to_line_x(pangoLayout, index, FALSE, &line, &xPos);

  PangoLayoutLine *layoutLine =
      pango_layout_get_line_readonly(pangoLayout, line);
  if (!layoutLine)
    return text.length();

  return layoutLine->start_index + layoutLine->length;
}

int TextLayout::moveWordLeft(int index) {
  if (index <= 0)
    return 0;

  int newIndex = moveLeft(index);
  const char *str = text.c_str();

  // Skip whitespace
  while (newIndex > 0 && (str[newIndex] == ' ' || str[newIndex] == '\t')) {
    newIndex = moveLeft(newIndex);
  }
  // Skip word characters
  while (newIndex > 0 && str[newIndex] != ' ' && str[newIndex] != '\t') {
    newIndex = moveLeft(newIndex);
  }

  return newIndex > 0 ? moveRight(newIndex) : 0;
}

int TextLayout::moveWordRight(int index) {
  if (index >= (int)text.length())
    return text.length();

  const char *str = text.c_str();
  int newIndex = index;

  // Skip word characters
  while (newIndex < (int)text.length() && str[newIndex] != ' ' &&
         str[newIndex] != '\t') {
    newIndex = moveRight(newIndex);
  }
  // Skip whitespace
  while (newIndex < (int)text.length() &&
         (str[newIndex] == ' ' || str[newIndex] == '\t')) {
    newIndex = moveRight(newIndex);
  }

  return newIndex;
}

} // namespace LUI
