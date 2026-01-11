#ifndef LUI_BUTTON_H
#define LUI_BUTTON_H

#include "../text/font_manager.h"
#include "widget.h"
#include <string>


namespace LUI {

enum class ButtonStyle {
  Primary,   // Filled with accent color
  Secondary, // Outlined
  Ghost,     // Text only
  Danger     // Red/destructive action
};

class Button : public Widget {
public:
  Button(const std::string &text = "Button");

  // Text
  void setText(const std::string &text) { this->text = text; }
  std::string getText() const { return text; }

  // Icon
  void setIcon(const std::string &icon) { this->icon = icon; }
  void setIconPosition(bool left) { iconOnLeft = left; }

  // Style
  void setStyle(ButtonStyle style) { this->style = style; }
  ButtonStyle getStyle() const { return style; }

  // Size
  void setFontSize(double size) { fontSize = size; }

  // Loading state
  void setLoading(bool loading) { this->loading = loading; }
  bool isLoading() const { return loading; }

  // Draw and events
  void draw(cairo_t *cr) override;
  bool handleEvent(const SDL_Event &event) override;
  void update(double dt) override;

private:
  std::string text;
  std::string icon;
  bool iconOnLeft = true;
  ButtonStyle style = ButtonStyle::Primary;
  double fontSize = 14;
  bool loading = false;
  double loadingAngle = 0;
  bool pressed = false;

  void drawBackground(cairo_t *cr, const Rect &rect);
  void drawContent(cairo_t *cr, const Rect &rect);
  void drawLoadingSpinner(cairo_t *cr, const Rect &rect);
};

} // namespace LUI

#endif // LUI_BUTTON_H
