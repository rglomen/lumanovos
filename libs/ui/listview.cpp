#include "listview.h"
#include "../animation/animator.h"
#include "../text/font_manager.h"
#include <SDL2/SDL.h>
#include <algorithm>


namespace LUI {

ListView::ListView() {
  bounds = {0, 0, 250, 300};
  focusable = true;
}

void ListView::addItem(const ListItem &item) { items.push_back(item); }

void ListView::addItem(const std::string &text, const std::string &icon) {
  ListItem item;
  item.text = text;
  item.icon = icon;
  item.iconColor = CurrentTheme.accent;
  items.push_back(item);
}

void ListView::removeItem(int index) {
  if (index >= 0 && index < (int)items.size()) {
    items.erase(items.begin() + index);
    if (selectedIndex >= (int)items.size()) {
      selectedIndex = items.size() - 1;
    }
  }
}

void ListView::clearItems() {
  items.clear();
  selectedIndex = -1;
  scrollY = targetScrollY = 0;
}

void ListView::setSelectedIndex(int index) {
  if (index != selectedIndex) {
    selectedIndex = index;
    if (onSelectionChanged)
      onSelectionChanged(index);
    ensureVisible(index);
  }
}

ListItem *ListView::getSelectedItem() {
  if (selectedIndex >= 0 && selectedIndex < (int)items.size()) {
    return &items[selectedIndex];
  }
  return nullptr;
}

int ListView::getItemAtPosition(int y) {
  Rect rect = getAbsoluteBounds();
  double localY = y - rect.y + scrollY;
  int index = (int)(localY / itemHeight);

  if (index >= 0 && index < (int)items.size()) {
    return index;
  }
  return -1;
}

void ListView::ensureVisible(int index) {
  if (index < 0 || index >= (int)items.size())
    return;

  double itemTop = index * itemHeight;
  double itemBottom = itemTop + itemHeight;
  double viewHeight = bounds.height;

  if (itemTop < targetScrollY) {
    targetScrollY = itemTop;
  } else if (itemBottom > targetScrollY + viewHeight) {
    targetScrollY = itemBottom - viewHeight;
  }
}

double ListView::getContentHeight() const { return items.size() * itemHeight; }

void ListView::draw(cairo_t *cr) {
  if (!visible)
    return;

  Rect rect = getAbsoluteBounds();
  const Theme &theme = CurrentTheme;

  // Background
  Renderer::fillRoundedRect(cr, rect, theme.cornerRadiusSmall,
                            theme.background);
  Renderer::strokeRoundedRect(cr, rect, theme.cornerRadiusSmall, theme.border,
                              1);

  // Clip to bounds
  cairo_save(cr);
  cairo_rectangle(cr, rect.x + 1, rect.y + 1, rect.width - 2, rect.height - 2);
  cairo_clip(cr);

  // Draw items
  int startItem = (int)(scrollY / itemHeight);
  int endItem = std::min((int)items.size(),
                         startItem + (int)(rect.height / itemHeight) + 2);

  for (int i = startItem; i < endItem; i++) {
    const ListItem &item = items[i];

    Rect itemRect = {rect.x, rect.y + i * itemHeight - scrollY, rect.width,
                     itemHeight};

    // Item background
    if (i == selectedIndex) {
      Renderer::fillRect(cr, itemRect, theme.accent);
    } else if (i == hoveredIndex) {
      Renderer::fillRect(cr, itemRect, theme.surfaceHover);
    }

    // Icon
    double textX = rect.x + 12;
    if (showIcons && !item.icon.empty()) {
      TextStyle iconStyle;
      iconStyle.fontSize = 18;
      iconStyle.fontFamily = "Sans";
      iconStyle.color =
          (i == selectedIndex) ? Color(255, 255, 255) : item.iconColor;

      Fonts.drawText(cr, item.icon, rect.x + 12,
                     itemRect.y + (itemHeight - 18) / 2, iconStyle);
      textX += 30;
    }

    // Text
    TextStyle textStyle;
    textStyle.fontSize = 14;
    textStyle.fontFamily = "Sans";
    textStyle.color =
        (i == selectedIndex) ? Color(255, 255, 255) : theme.textPrimary;
    if (!item.enabled)
      textStyle.color = theme.textDisabled;

    Fonts.drawText(cr, item.text, textX, itemRect.y + (itemHeight - 14) / 2,
                   textStyle);

    // Subtext
    if (!item.subtext.empty()) {
      TextStyle subStyle;
      subStyle.fontSize = 11;
      subStyle.fontFamily = "Sans";
      subStyle.color = (i == selectedIndex) ? Color(255, 255, 255, 0.7 * 255)
                                            : theme.textSecondary;

      // This would need multi-line layout, simplified here
    }
  }

  cairo_restore(cr);

  // Scrollbar
  double contentHeight = getContentHeight();
  if (contentHeight > rect.height) {
    double scrollBarHeight = rect.height * rect.height / contentHeight;
    double scrollBarY = rect.y + (scrollY / contentHeight) * rect.height;

    Rect scrollBarRect = {rect.x + rect.width - 6, scrollBarY, 4,
                          scrollBarHeight};

    Renderer::fillRoundedRect(cr, scrollBarRect, 2,
                              theme.accent.withAlpha(0.5));
  }

  // Focus ring
  if (focused) {
    Renderer::strokeRoundedRect(cr, rect.inset(-2), theme.cornerRadiusSmall + 2,
                                theme.accent.withAlpha(0.4), 2);
  }
}

bool ListView::handleEvent(const SDL_Event &event) {
  if (!visible || !enabled)
    return false;

  if (event.type == SDL_MOUSEMOTION) {
    int mx = event.motion.x;
    int my = event.motion.y;

    hovered = containsPoint(mx, my);
    hoveredIndex = hovered ? getItemAtPosition(my) : -1;
  }

  if (event.type == SDL_MOUSEBUTTONDOWN &&
      event.button.button == SDL_BUTTON_LEFT) {
    int mx = event.button.x;
    int my = event.button.y;

    if (containsPoint(mx, my)) {
      focus();
      int index = getItemAtPosition(my);

      if (index >= 0 && items[index].enabled) {
        // Check for double click
        double currentTime = SDL_GetTicks() / 1000.0;
        if (index == lastClickedIndex && currentTime - lastClickTime < 0.3) {
          if (onItemDoubleClicked)
            onItemDoubleClicked(index);
        } else {
          setSelectedIndex(index);
          if (onItemClicked)
            onItemClicked(index);
        }

        lastClickedIndex = index;
        lastClickTime = currentTime;
      }
      return true;
    }
  }

  if (event.type == SDL_MOUSEWHEEL) {
    int mx, my;
    SDL_GetMouseState(&mx, &my);

    if (containsPoint(mx, my)) {
      targetScrollY -= event.wheel.y * 30;
      targetScrollY =
          std::clamp(targetScrollY, 0.0,
                     std::max(0.0, getContentHeight() - bounds.height));
      return true;
    }
  }

  // Keyboard navigation
  if (focused && event.type == SDL_KEYDOWN) {
    switch (event.key.keysym.sym) {
    case SDLK_UP:
      if (selectedIndex > 0) {
        setSelectedIndex(selectedIndex - 1);
      }
      return true;
    case SDLK_DOWN:
      if (selectedIndex < (int)items.size() - 1) {
        setSelectedIndex(selectedIndex + 1);
      }
      return true;
    case SDLK_HOME:
      setSelectedIndex(0);
      return true;
    case SDLK_END:
      setSelectedIndex(items.size() - 1);
      return true;
    case SDLK_RETURN:
      if (selectedIndex >= 0 && onItemDoubleClicked) {
        onItemDoubleClicked(selectedIndex);
      }
      return true;
    }
  }

  return Widget::handleEvent(event);
}

void ListView::update(double dt) {
  Widget::update(dt);

  // Smooth scrolling
  if (std::abs(scrollY - targetScrollY) > 0.5) {
    scrollY = lerp(scrollY, targetScrollY, std::min(1.0, dt * 15));
  } else {
    scrollY = targetScrollY;
  }
}

} // namespace LUI
