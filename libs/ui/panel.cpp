#include "panel.h"
#include "../text/font_manager.h"

namespace LUI {

Panel::Panel() {}

void Panel::draw(cairo_t *cr) {
  if (!visible)
    return;

  Rect rect = getAbsoluteBounds();
  const Theme &theme = CurrentTheme;
  double radius = (cornerRadius >= 0) ? cornerRadius : theme.cornerRadius;

  // Draw shadow
  if (hasShadow) {
    Renderer::drawShadow(cr, rect, radius, theme.shadowBlur, 0, 4,
                         theme.shadowColor);
  }

  // Draw background based on style
  Color bgColor = theme.surface;
  Color borderColor = theme.border;

  switch (panelStyle) {
  case PanelStyle::Raised:
    bgColor = theme.surface.lighter(0.05);
    break;
  case PanelStyle::Sunken:
    bgColor = theme.background;
    break;
  case PanelStyle::Transparent:
    bgColor = theme.surface.withAlpha(0.8);
    break;
  case PanelStyle::Blurred:
    bgColor = theme.surface.withAlpha(0.9);
    break;
  default:
    break;
  }

  Renderer::fillRoundedRect(cr, rect, radius, bgColor);

  if (hasBorder) {
    Renderer::strokeRoundedRect(cr, rect, radius, borderColor, 1);
  }

  // Draw title if set
  double contentY = rect.y;
  if (!title.empty()) {
    Rect titleRect = {rect.x, rect.y, rect.width, 32};

    // Title background
    Renderer::fillRoundedRectGradientV(cr, {rect.x, rect.y, rect.width, 32},
                                       radius, theme.windowHeader,
                                       theme.windowHeader.darker(0.02));

    // Title text
    TextStyle textStyle;
    textStyle.fontSize = 13;
    textStyle.fontFamily = "Sans";
    textStyle.weight = FontWeight::Medium;
    textStyle.color = theme.textPrimary;
    textStyle.align = TextAlign::Left;
    textStyle.valign = TextVAlign::Middle;

    Fonts.drawTextInRect(cr, title, {rect.x + 12, rect.y, rect.width - 24, 32},
                         textStyle);

    // Separator line
    Renderer::drawLine(cr, rect.x, rect.y + 32, rect.x + rect.width,
                       rect.y + 32, theme.separator, 1);

    contentY += 32;
  }

  // Draw children
  Widget::draw(cr);
}

} // namespace LUI
