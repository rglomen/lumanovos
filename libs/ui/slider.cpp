#include "slider.h"
#include "../animation/animator.h"
#include "../text/font_manager.h"
#include <algorithm>
#include <cmath>

namespace LUI {

Slider::Slider() {
  bounds = {0, 0, 200, 24};
  focusable = true;
}

void Slider::setValue(double newValue) {
  newValue = std::clamp(newValue, minValue, maxValue);

  if (step > 0) {
    newValue = std::round((newValue - minValue) / step) * step + minValue;
  }

  if (value != newValue) {
    value = newValue;
    if (onValueChanged)
      onValueChanged(value);
  }
}

void Slider::setRange(double min, double max) {
  minValue = min;
  maxValue = max;
  setValue(value); // Clamp current value
}

double Slider::getThumbPosition() const {
  if (maxValue == minValue)
    return 0;
  double normalized = (value - minValue) / (maxValue - minValue);

  if (isVertical) {
    return bounds.height * (1 - normalized);
  } else {
    return bounds.width * normalized;
  }
}

double Slider::valueFromPosition(double pos) const {
  double normalized;
  if (isVertical) {
    normalized = 1 - (pos / bounds.height);
  } else {
    normalized = pos / bounds.width;
  }

  normalized = std::clamp(normalized, 0.0, 1.0);
  return minValue + normalized * (maxValue - minValue);
}

void Slider::updateValueFromMouse(int x, int y) {
  Rect rect = getAbsoluteBounds();
  double pos = isVertical ? (y - rect.y) : (x - rect.x);
  setValue(valueFromPosition(pos));
}

void Slider::draw(cairo_t *cr) {
  if (!visible)
    return;

  Rect rect = getAbsoluteBounds();
  const Theme &theme = CurrentTheme;
  double thumbPos = getThumbPosition();

  // Track
  Rect trackRect;
  if (isVertical) {
    double trackWidth = 4;
    trackRect = {rect.x + (rect.width - trackWidth) / 2, rect.y, trackWidth,
                 rect.height};
  } else {
    double trackHeight = 4;
    trackRect = {rect.x, rect.y + (rect.height - trackHeight) / 2, rect.width,
                 trackHeight};
  }

  Renderer::fillRoundedRect(cr, trackRect, 2, theme.background);

  // Filled portion
  Rect filledRect = trackRect;
  if (isVertical) {
    filledRect.y = rect.y + thumbPos;
    filledRect.height = rect.height - thumbPos;
  } else {
    filledRect.width = thumbPos;
  }
  Renderer::fillRoundedRect(cr, filledRect, 2, theme.accent);

  // Thumb
  double thumbRadius = 8 + 2 * thumbAnim;
  double thumbX, thumbY;

  if (isVertical) {
    thumbX = rect.x + rect.width / 2;
    thumbY = rect.y + thumbPos;
  } else {
    thumbX = rect.x + thumbPos;
    thumbY = rect.y + rect.height / 2;
  }

  // Thumb shadow
  Renderer::fillCircle(cr, thumbX, thumbY + 2, thumbRadius,
                       Color(0, 0, 0, 0.2));

  // Thumb fill
  Color thumbColor = Color::lerp(Color(255, 255, 255), theme.accent, thumbAnim);
  Renderer::fillCircle(cr, thumbX, thumbY, thumbRadius, thumbColor);

  // Thumb border
  Renderer::strokeCircle(cr, thumbX, thumbY, thumbRadius, theme.border, 1);

  // Value label
  if (showValue && (hovered || dragging || focused)) {
    char valueStr[32];
    snprintf(valueStr, sizeof(valueStr), "%.0f", value);

    TextStyle style;
    style.fontSize = 11;
    style.fontFamily = "Sans";
    style.color = theme.textPrimary;
    style.align = TextAlign::Center;

    double labelY = isVertical ? thumbY - 20 : rect.y - 20;
    double labelX = isVertical ? thumbX : thumbX;

    Fonts.drawText(cr, valueStr, labelX - 15, labelY, style);
  }

  // Focus ring
  if (focused) {
    Rect focusRect = rect.inset(-3);
    Renderer::strokeRoundedRect(cr, focusRect, theme.cornerRadiusSmall,
                                theme.accent.withAlpha(0.4), 2);
  }
}

bool Slider::handleEvent(const SDL_Event &event) {
  if (!visible || !enabled)
    return false;

  if (event.type == SDL_MOUSEMOTION) {
    int mx = event.motion.x;
    int my = event.motion.y;

    bool wasHovered = hovered;
    hovered = containsPoint(mx, my);

    if (hovered != wasHovered) {
      Animate.animate(&thumbAnim, hovered ? 1.0 : 0.0, 0.15);
    }

    if (dragging) {
      updateValueFromMouse(mx, my);
      return true;
    }
  }

  if (event.type == SDL_MOUSEBUTTONDOWN &&
      event.button.button == SDL_BUTTON_LEFT) {
    int mx = event.button.x;
    int my = event.button.y;

    if (containsPoint(mx, my)) {
      dragging = true;
      focus();
      Animate.animate(&thumbAnim, 1.0, 0.1);
      updateValueFromMouse(mx, my);
      return true;
    }
  }

  if (event.type == SDL_MOUSEBUTTONUP &&
      event.button.button == SDL_BUTTON_LEFT) {
    if (dragging) {
      dragging = false;
      Animate.animate(&thumbAnim, hovered ? 1.0 : 0.0, 0.2);
      return true;
    }
  }

  // Keyboard
  if (focused && event.type == SDL_KEYDOWN) {
    double delta = step > 0 ? step : (maxValue - minValue) / 100;

    switch (event.key.keysym.sym) {
    case SDLK_LEFT:
    case SDLK_DOWN:
      setValue(value - delta);
      return true;
    case SDLK_RIGHT:
    case SDLK_UP:
      setValue(value + delta);
      return true;
    case SDLK_HOME:
      setValue(minValue);
      return true;
    case SDLK_END:
      setValue(maxValue);
      return true;
    }
  }

  return Widget::handleEvent(event);
}

} // namespace LUI
