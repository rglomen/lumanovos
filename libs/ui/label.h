#ifndef LUI_LABEL_H
#define LUI_LABEL_H

#include "../text/font_manager.h"
#include "widget.h"
#include <string>


namespace LUI {

class Label : public Widget {
public:
  Label(const std::string &text = "");

  void setText(const std::string &text) { this->text = text; }
  std::string getText() const { return text; }

  void setStyle(const TextStyle &style) { textStyle = style; }
  TextStyle &getStyle() { return textStyle; }

  void setFontSize(double size) { textStyle.fontSize = size; }
  void setColor(const Color &color) { textStyle.color = color; }
  void setAlign(TextAlign align) { textStyle.align = align; }
  void setWeight(FontWeight weight) { textStyle.weight = weight; }

  void draw(cairo_t *cr) override;

private:
  std::string text;
  TextStyle textStyle;
};

} // namespace LUI

#endif // LUI_LABEL_H
