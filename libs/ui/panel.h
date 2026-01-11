#ifndef LUI_PANEL_H
#define LUI_PANEL_H

#include "widget.h"
#include <string>

namespace LUI {

enum class PanelStyle { Default, Raised, Sunken, Transparent, Blurred };

class Panel : public Container {
public:
  Panel();

  void setTitle(const std::string &title) { this->title = title; }
  std::string getTitle() const { return title; }

  void setStyle(PanelStyle style) { this->panelStyle = style; }
  void setCornerRadius(double radius) { this->cornerRadius = radius; }
  void setHasShadow(bool shadow) { this->hasShadow = shadow; }
  void setHasBorder(bool border) { this->hasBorder = border; }

  void draw(cairo_t *cr) override;

private:
  std::string title;
  PanelStyle panelStyle = PanelStyle::Default;
  double cornerRadius = -1; // -1 = use theme default
  bool hasShadow = false;
  bool hasBorder = true;
};

} // namespace LUI

#endif // LUI_PANEL_H
