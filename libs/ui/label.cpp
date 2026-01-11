#include "label.h"

namespace LUI {

Label::Label(const std::string &text) : text(text) {
  textStyle.fontFamily = "Sans";
  textStyle.fontSize = 14;
  textStyle.color = CurrentTheme.textPrimary;
}

void Label::draw(cairo_t *cr) {
  if (!visible || text.empty())
    return;

  Rect rect = getAbsoluteBounds();

  textStyle.valign = TextVAlign::Middle;
  textStyle.maxWidth = rect.width;
  textStyle.ellipsize = true;

  Fonts.drawTextInRect(cr, text, rect, textStyle);

  Widget::draw(cr);
}

} // namespace LUI
