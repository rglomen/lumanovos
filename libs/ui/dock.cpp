#include "dock.h"
#include "../animation/animator.h"
#include "../text/font_manager.h"
#include <cmath>
#include <ctime>

namespace LUI {

// ============================================================================
// DOCK
// ============================================================================
Dock::Dock() { bounds = {0, 0, 400, 64}; }

void Dock::addItem(const DockItem &item) { items.push_back(item); }

void Dock::setItemRunning(int index, bool running) {
  if (index >= 0 && index < (int)items.size()) {
    items[index].isRunning = running;
  }
}

void Dock::bounceItem(int index) {
  if (index >= 0 && index < (int)items.size()) {
    items[index].bounceAnim = 1.0;
  }
}

void Dock::clearItems() { items.clear(); }

Rect Dock::getItemRect(int index) {
  double totalWidth =
      items.size() * itemSize + (items.size() - 1) * itemSpacing + 2 * padding;
  double startX = bounds.x + (bounds.width - totalWidth) / 2 + padding;

  return {startX + index * (itemSize + itemSpacing), bounds.y + padding,
          itemSize, itemSize};
}

int Dock::getItemAtPosition(int x, int y) {
  for (int i = 0; i < (int)items.size(); i++) {
    Rect rect = getItemRect(i);
    if (rect.contains(x, y)) {
      return i;
    }
  }
  return -1;
}

void Dock::draw(cairo_t *cr) {
  if (!visible)
    return;

  const Theme &theme = CurrentTheme;

  // Calculate dock dimensions
  double totalWidth =
      items.size() * itemSize + (items.size() - 1) * itemSpacing + 2 * padding;
  double dockHeight = itemSize + 2 * padding;

  Rect dockRect = {bounds.x + (bounds.width - totalWidth) / 2,
                   bounds.y + (bounds.height - dockHeight) / 2, totalWidth,
                   dockHeight};

  // Draw dock background with blur effect
  Renderer::drawShadow(cr, dockRect, 16, 20, 0, 5, Color(0, 0, 0, 0.3));
  Renderer::fillRoundedRect(cr, dockRect, 16, theme.dockBg);
  Renderer::strokeRoundedRect(cr, dockRect, 16, theme.border.withAlpha(0.3), 1);

  // Draw items
  for (int i = 0; i < (int)items.size(); i++) {
    DockItem &item = items[i];
    Rect itemRect = getItemRect(i);

    // Apply hover animation (scale up)
    double scale = 1.0 + 0.15 * item.hoverAnim;
    double bounceOffset = -15 * item.bounceAnim;

    double cx = itemRect.centerX();
    double cy = itemRect.centerY() + bounceOffset;
    double halfSize = (itemSize / 2) * scale;

    Rect scaledRect = {cx - halfSize, cy - halfSize, halfSize * 2,
                       halfSize * 2};

    // Item background
    Renderer::fillRoundedRect(cr, scaledRect, 12 * scale, item.color);

    // Icon/letter
    TextStyle iconStyle;
    iconStyle.fontSize = 22 * scale;
    iconStyle.fontFamily = "Sans";
    iconStyle.weight = FontWeight::Bold;
    iconStyle.color = Color(255, 255, 255);
    iconStyle.align = TextAlign::Center;
    iconStyle.valign = TextVAlign::Middle;

    Fonts.drawTextInRect(cr, item.icon, scaledRect, iconStyle);

    // Running indicator dot
    if (item.isRunning) {
      double dotY = itemRect.y + itemSize + 6;
      Renderer::fillCircle(cr, cx, dotY, 3, theme.textPrimary);
    }

    // Tooltip on hover
    if (i == hoveredIndex && item.hoverAnim > 0.5) {
      TextStyle tooltipStyle;
      tooltipStyle.fontSize = 12;
      tooltipStyle.fontFamily = "Sans";
      tooltipStyle.color = theme.textPrimary;

      TextMetrics metrics = Fonts.measureText(cr, item.name, tooltipStyle);

      Rect tooltipRect = {cx - metrics.width / 2 - 8, itemRect.y - 28,
                          metrics.width + 16, 22};

      Renderer::fillRoundedRect(cr, tooltipRect, 6, theme.surface);
      Renderer::strokeRoundedRect(cr, tooltipRect, 6, theme.border, 1);

      tooltipStyle.align = TextAlign::Center;
      tooltipStyle.valign = TextVAlign::Middle;
      Fonts.drawTextInRect(cr, item.name, tooltipRect, tooltipStyle);
    }
  }
}

bool Dock::handleEvent(const SDL_Event &event) {
  if (!visible || !enabled)
    return false;

  if (event.type == SDL_MOUSEMOTION) {
    int mx = event.motion.x;
    int my = event.motion.y;

    int oldHovered = hoveredIndex;
    hoveredIndex = getItemAtPosition(mx, my);

    // Update hover animations
    for (int i = 0; i < (int)items.size(); i++) {
      double target = (i == hoveredIndex) ? 1.0 : 0.0;
      Animate.animate(&items[i].hoverAnim, target, 0.15, Easing::outQuad);
    }
  }

  if (event.type == SDL_MOUSEBUTTONDOWN &&
      event.button.button == SDL_BUTTON_LEFT) {
    int mx = event.button.x;
    int my = event.button.y;
    int index = getItemAtPosition(mx, my);

    if (index >= 0 && onItemClicked) {
      onItemClicked(index);
      return true;
    }
  }

  return Widget::handleEvent(event);
}

void Dock::update(double dt) {
  Widget::update(dt);

  // Update bounce animations
  for (auto &item : items) {
    if (item.bounceAnim > 0) {
      // Spring-like bounce
      item.bounceAnim *= 0.9;
      if (item.bounceAnim < 0.01) {
        item.bounceAnim = 0;
      }
    }
  }
}

// ============================================================================
// TOP PANEL
// ============================================================================
TopPanel::TopPanel() {
  bounds = {0, 0, 1280, 28};
  updateTime();
}

void TopPanel::updateTime() {
  time_t now = time(nullptr);
  struct tm *t = localtime(&now);
  char buf[32];
  strftime(buf, sizeof(buf), "%H:%M", t);
  currentTime = buf;
}

void TopPanel::draw(cairo_t *cr) {
  if (!visible)
    return;

  Rect rect = getAbsoluteBounds();
  const Theme &theme = CurrentTheme;

  // Background
  Renderer::fillRectGradientV(cr, rect, theme.panelBg.lighter(0.02),
                              theme.panelBg);

  // Bottom border
  Renderer::drawLine(cr, rect.x, rect.bottom(), rect.right(), rect.bottom(),
                     theme.separator, 1);

  // System name (left)
  Rect menuRect = {rect.x, rect.y, 120, rect.height};

  if (menuHovered) {
    Renderer::fillRect(cr, menuRect, theme.surfaceHover);
  }

  TextStyle nameStyle;
  nameStyle.fontSize = 13;
  nameStyle.fontFamily = "Sans";
  nameStyle.weight = FontWeight::Bold;
  nameStyle.color = theme.textPrimary;
  nameStyle.align = TextAlign::Center;
  nameStyle.valign = TextVAlign::Middle;

  Fonts.drawTextInRect(cr, systemName, menuRect, nameStyle);

  // Clock (center)
  if (showClock) {
    TextStyle clockStyle;
    clockStyle.fontSize = 13;
    clockStyle.fontFamily = "Sans";
    clockStyle.weight = FontWeight::Medium;
    clockStyle.color = theme.textPrimary;
    clockStyle.align = TextAlign::Center;
    clockStyle.valign = TextVAlign::Middle;

    Fonts.drawTextInRect(cr, currentTime, rect, clockStyle);
  }

  // System menu (right)
  Rect systemRect = {rect.right() - 100, rect.y, 100, rect.height};

  if (systemMenuHovered) {
    Renderer::fillRect(cr, systemRect, theme.surfaceHover);
  }

  // Menu icon (three dots or hamburger)
  double dotX = systemRect.right() - 20;
  double dotY = systemRect.centerY();
  for (int i = 0; i < 3; i++) {
    Renderer::fillCircle(cr, dotX, dotY - 6 + i * 6, 2, theme.textSecondary);
  }
}

bool TopPanel::handleEvent(const SDL_Event &event) {
  if (!visible || !enabled)
    return false;

  Rect rect = getAbsoluteBounds();

  if (event.type == SDL_MOUSEMOTION) {
    int mx = event.motion.x;
    int my = event.motion.y;

    Rect menuRect = {rect.x, rect.y, 120, rect.height};
    Rect systemRect = {rect.right() - 100, rect.y, 100, rect.height};

    bool wasMenuHovered = menuHovered;
    bool wasSystemHovered = systemMenuHovered;

    menuHovered = menuRect.contains(mx, my);
    systemMenuHovered = systemRect.contains(mx, my);

    if (menuHovered != wasMenuHovered) {
      Animate.animate(&menuHoverAnim, menuHovered ? 1.0 : 0.0, 0.15);
    }
    if (systemMenuHovered != wasSystemHovered) {
      Animate.animate(&systemMenuHoverAnim, systemMenuHovered ? 1.0 : 0.0,
                      0.15);
    }
  }

  if (event.type == SDL_MOUSEBUTTONDOWN &&
      event.button.button == SDL_BUTTON_LEFT) {
    if (menuHovered && onMenuClicked) {
      onMenuClicked();
      return true;
    }
    if (systemMenuHovered && onSystemMenuClicked) {
      onSystemMenuClicked();
      return true;
    }
  }

  return Widget::handleEvent(event);
}

void TopPanel::update(double dt) {
  Widget::update(dt);

  // Update clock every second
  static double clockTimer = 0;
  clockTimer += dt;
  if (clockTimer >= 1.0) {
    clockTimer = 0;
    updateTime();
  }
}

} // namespace LUI
