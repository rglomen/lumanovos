#include "widget.h"
#include "../animation/animator.h"
#include <algorithm>

namespace LUI {

// Widget implementation
Widget::Widget() {}

void Widget::setBounds(const Rect &bounds) {
  this->bounds = bounds;
  setNeedsLayout();
}

Rect Widget::getAbsoluteBounds() const {
  if (parent) {
    Rect parentBounds = parent->getAbsoluteBounds();
    return Rect(parentBounds.x + bounds.x, parentBounds.y + bounds.y,
                bounds.width, bounds.height);
  }
  return bounds;
}

void Widget::addChild(WidgetPtr child) {
  if (child) {
    child->setParent(this);
    children.push_back(child);
    setNeedsLayout();
  }
}

void Widget::removeChild(WidgetPtr child) {
  children.erase(std::remove(children.begin(), children.end(), child),
                 children.end());
  setNeedsLayout();
}

void Widget::clearChildren() {
  for (auto &child : children) {
    child->setParent(nullptr);
  }
  children.clear();
  setNeedsLayout();
}

void Widget::focus() {
  if (focusable && enabled) {
    FocusManager::instance().setFocus(this);
  }
}

void Widget::blur() {
  if (focused) {
    FocusManager::instance().clearFocus();
  }
}

void Widget::draw(cairo_t *cr) {
  if (!visible)
    return;

  // Apply clipping
  Rect absBounds = getAbsoluteBounds();
  cairo_save(cr);
  cairo_rectangle(cr, absBounds.x, absBounds.y, absBounds.width,
                  absBounds.height);
  cairo_clip(cr);

  // Apply opacity
  if (opacity < 1.0) {
    cairo_push_group(cr);
  }

  // Draw children
  drawChildren(cr);

  // Apply opacity
  if (opacity < 1.0) {
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, opacity);
  }

  cairo_restore(cr);
}

void Widget::drawChildren(cairo_t *cr) {
  for (auto &child : children) {
    child->draw(cr);
  }
}

bool Widget::handleEvent(const SDL_Event &event) {
  if (!visible || !enabled)
    return false;

  // Handle children first (reverse order for z-index)
  for (auto it = children.rbegin(); it != children.rend(); ++it) {
    if ((*it)->handleEvent(event)) {
      return true;
    }
  }

  // Handle mouse events
  if (event.type == SDL_MOUSEMOTION) {
    int mx = event.motion.x;
    int my = event.motion.y;
    bool wasHovered = hovered;
    hovered = containsPoint(mx, my);

    if (hovered && !wasHovered && onHover) {
      onHover();
    }

    // Update hover animation
    Animate.animate(&hoverAnim, hovered ? 1.0 : 0.0, 0.15);
  }

  if (event.type == SDL_MOUSEBUTTONDOWN &&
      event.button.button == SDL_BUTTON_LEFT) {
    int mx = event.button.x;
    int my = event.button.y;

    if (containsPoint(mx, my)) {
      if (focusable) {
        focus();
      }
      Animate.animate(&pressAnim, 1.0, 0.1);
      return true;
    }
  }

  if (event.type == SDL_MOUSEBUTTONUP &&
      event.button.button == SDL_BUTTON_LEFT) {
    int mx = event.button.x;
    int my = event.button.y;

    Animate.animate(&pressAnim, 0.0, 0.2);

    if (containsPoint(mx, my) && onClick) {
      onClick();
      return true;
    }
  }

  return false;
}

void Widget::update(double dt) {
  // Update layout if needed
  if (needsLayout) {
    layout();
    needsLayout = false;
  }

  // Update children
  for (auto &child : children) {
    child->update(dt);
  }
}

void Widget::layout() {
  // Override in subclasses
}

bool Widget::containsPoint(double x, double y) const {
  Rect absBounds = getAbsoluteBounds();
  return absBounds.contains(x, y);
}

bool Widget::handleEventChildren(const SDL_Event &event) {
  for (auto it = children.rbegin(); it != children.rend(); ++it) {
    if ((*it)->handleEvent(event)) {
      return true;
    }
  }
  return false;
}

// Container implementation
Container::Container() {}

void Container::draw(cairo_t *cr) {
  if (!visible)
    return;

  Widget::draw(cr);
}

void Container::layout() {
  if (layoutType == Layout::None) {
    return;
  }

  double x = bounds.x + padding;
  double y = bounds.y + padding;

  for (auto &child : children) {
    Rect childBounds = child->getBounds();

    if (layoutType == Layout::Vertical) {
      child->setBounds({x, y, bounds.width - 2 * padding, childBounds.height});
      y += childBounds.height + spacing;
    } else if (layoutType == Layout::Horizontal) {
      child->setBounds({x, y, childBounds.width, bounds.height - 2 * padding});
      x += childBounds.width + spacing;
    }
  }
}

// FocusManager implementation
FocusManager &FocusManager::instance() {
  static FocusManager instance;
  return instance;
}

void FocusManager::setFocus(Widget *widget) {
  if (focusedWidget == widget)
    return;

  if (focusedWidget) {
    focusedWidget->focused = false;
    Animate.animate(&focusedWidget->focusAnim, 0.0, 0.2);
    if (focusedWidget->onBlur) {
      focusedWidget->onBlur();
    }
  }

  focusedWidget = widget;

  if (focusedWidget) {
    focusedWidget->focused = true;
    Animate.animate(&focusedWidget->focusAnim, 1.0, 0.2);
    if (focusedWidget->onFocus) {
      focusedWidget->onFocus();
    }
  }
}

void FocusManager::clearFocus() { setFocus(nullptr); }

void FocusManager::registerWidget(Widget *widget) {
  if (widget && widget->isFocusable()) {
    focusableWidgets.push_back(widget);
  }
}

void FocusManager::unregisterWidget(Widget *widget) {
  focusableWidgets.erase(
      std::remove(focusableWidgets.begin(), focusableWidgets.end(), widget),
      focusableWidgets.end());
}

void FocusManager::handleTabNavigation(bool reverse) {
  if (focusableWidgets.empty())
    return;

  auto it = std::find(focusableWidgets.begin(), focusableWidgets.end(),
                      focusedWidget);

  if (reverse) {
    if (it == focusableWidgets.begin() || it == focusableWidgets.end()) {
      setFocus(focusableWidgets.back());
    } else {
      setFocus(*(--it));
    }
  } else {
    if (it == focusableWidgets.end() || it == focusableWidgets.end() - 1) {
      setFocus(focusableWidgets.front());
    } else {
      setFocus(*(++it));
    }
  }
}

} // namespace LUI
