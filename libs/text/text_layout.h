#ifndef LUI_TEXT_LAYOUT_H
#define LUI_TEXT_LAYOUT_H

#include "../core/renderer.h"
#include "font_manager.h"
#include <pango/pangocairo.h>
#include <string>
#include <vector>


namespace LUI {

// Text cursor position
struct CursorPosition {
  int line;
  int column;
  int index; // UTF-8 byte index
};

// Text selection range
struct TextSelection {
  int start;
  int end;

  bool empty() const { return start == end; }
  int length() const { return end > start ? end - start : start - end; }
  int min() const { return start < end ? start : end; }
  int max() const { return start > end ? start : end; }
};

// Rich text span
struct TextSpan {
  int start;
  int end;
  TextStyle style;
};

// Multiline text layout with editing support
class TextLayout {
public:
  TextLayout();
  ~TextLayout();

  // Text content
  void setText(const std::string &text);
  const std::string &getText() const { return text; }

  // Styling
  void setStyle(const TextStyle &style);
  void addSpan(const TextSpan &span);
  void clearSpans();

  // Layout constraints
  void setWidth(double width);
  void setHeight(double height);
  void setWrap(bool wrap);

  // Build layout
  void layout(cairo_t *cr);

  // Drawing
  void draw(cairo_t *cr, double x, double y);
  void drawWithSelection(cairo_t *cr, double x, double y,
                         const TextSelection &selection,
                         const Color &selectionColor);
  void drawCursor(cairo_t *cr, double x, double y, int cursorIndex,
                  const Color &cursorColor);

  // Hit testing
  int getIndexAtPosition(double x, double y);
  Rect getCursorRect(int index);

  // Metrics
  double getWidth() const;
  double getHeight() const;
  int getLineCount() const;
  double getLineHeight(int line) const;

  // Cursor navigation
  int moveLeft(int index);
  int moveRight(int index);
  int moveUp(int index);
  int moveDown(int index);
  int moveToLineStart(int index);
  int moveToLineEnd(int index);
  int moveWordLeft(int index);
  int moveWordRight(int index);

private:
  std::string text;
  TextStyle baseStyle;
  std::vector<TextSpan> spans;

  double layoutWidth = -1;
  double layoutHeight = -1;
  bool wrapEnabled = true;

  PangoLayout *pangoLayout = nullptr;
  bool dirty = true;

  void invalidate() { dirty = true; }
  void applySpans();
};

} // namespace LUI

#endif // LUI_TEXT_LAYOUT_H
