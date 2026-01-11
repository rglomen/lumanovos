#include "button.h"
#include "../animation/animator.h"
#include <cmath>

namespace LUI {

Button::Button(const std::string &text) : text(text) {
  focusable = true;
  bounds = {0, 0, 100, 36};
}

void Button::draw(cairo_t *cr) {
  if (!visible)
    return;

  Rect rect = getAbsoluteBounds();

  // Draw background
  drawBackground(cr, rect);

  // Draw content or loading spinner
  if (loading) {
    drawLoadingSpinner(cr, rect);
  } else {
    drawContent(cr, rect);
  }

  // Draw focus ring
  if (focused) {
    double focusOffset = 3 * focusAnim;
    Rect focusRect = {rect.x - focusOffset, rect.y - focusOffset,
                      rect.width + 2 * focusOffset,
                      rect.height + 2 * focusOffset};

    Color focusColor = CurrentTheme.accent.withAlpha(0.4 * focusAnim);
    Renderer::strokeRoundedRect(
        cr, focusRect, CurrentTheme.cornerRadius + focusOffset, focusColor, 2);
  }
}

void Button::drawBackground(cairo_t *cr, const Rect &rect) {
  const Theme &theme = CurrentTheme;
  Color bgColor;
  Color borderColor = theme.border;

  // Determine base color based on style
  switch (style) {
  case ButtonStyle::Primary:
    bgColor = Color::lerp(theme.accent, theme.accentHover, hoverAnim);
    if (pressed || pressAnim > 0.5) {
      bgColor = theme.accentPressed;
    }
    break;

  case ButtonStyle::Secondary:
    bgColor = Color::lerp(theme.surface, theme.surfaceHover, hoverAnim);
    if (pressed) {
      bgColor = theme.surfaceActive;
    }
    borderColor = Color::lerp(theme.border, theme.accent, hoverAnim);
    break;

  case ButtonStyle::Ghost:
    bgColor = theme.surface.withAlpha(0.0 + 0.1 * hoverAnim);
    break;

  case ButtonStyle::Danger:
    bgColor = Color::lerp(theme.error, theme.error.lighter(0.1), hoverAnim);
    if (pressed) {
      bgColor = theme.error.darker(0.1);
    }
    break;
  }

  // Apply disabled state
  if (!enabled) {
    bgColor = theme.surface;
    borderColor = theme.border.withAlpha(0.5);
  }

  // Apply press animation (scale effect)
  Rect drawRect = rect;
  if (pressAnim > 0) {
    double scale = 1.0 - 0.02 * pressAnim;
    double offsetX = rect.width * (1 - scale) / 2;
    double offsetY = rect.height * (1 - scale) / 2;
    drawRect = {rect.x + offsetX, rect.y + offsetY, rect.width * scale,
                rect.height * scale};
  }

  // Draw shadow for primary buttons
  if (style == ButtonStyle::Primary && enabled) {
    Renderer::drawShadow(cr, drawRect, theme.cornerRadius, 8, 0, 2,
                         theme.accent.withAlpha(0.3));
  }

  // Draw background
  Renderer::fillRoundedRect(cr, drawRect, theme.cornerRadius, bgColor);

  // Draw border for secondary style
  if (style == ButtonStyle::Secondary) {
    Renderer::strokeRoundedRect(cr, drawRect, theme.cornerRadius, borderColor,
                                1);
  }
}

void Button::drawContent(cairo_t *cr, const Rect &rect) {
  const Theme &theme = CurrentTheme;
  Color textColor;

  switch (style) {
  case ButtonStyle::Primary:
  case ButtonStyle::Danger:
    textColor = Color(255, 255, 255);
    break;
  case ButtonStyle::Secondary:
  case ButtonStyle::Ghost:
    textColor = theme.textPrimary;
    break;
  }

  if (!enabled) {
    textColor = theme.textDisabled;
  }

  // Draw text centered
  TextStyle textStyle;
  textStyle.fontSize = fontSize;
  textStyle.fontFamily = "Sans";
  textStyle.weight = FontWeight::Medium;
  textStyle.color = textColor;
  textStyle.align = TextAlign::Center;
  textStyle.valign = TextVAlign::Middle;

  Fonts.drawTextInRect(cr, text, rect, textStyle);
}

void Button::drawLoadingSpinner(cairo_t *cr, const Rect &rect) {
  double cx = rect.centerX();
  double cy = rect.centerY();
  double radius = std::min(rect.width, rect.height) / 4;

  Color spinnerColor =
      (style == ButtonStyle::Primary || style == ButtonStyle::Danger)
          ? Color(255, 255, 255)
          : CurrentTheme.accent;

  cairo_save(cr);
  cairo_translate(cr, cx, cy);
  cairo_rotate(cr, loadingAngle);

  // Draw spinning arc
  cairo_set_line_width(cr, 2);
  Renderer::setColor(cr, spinnerColor);
  cairo_arc(cr, 0, 0, radius, 0, M_PI * 1.5);
  cairo_stroke(cr);

  cairo_restore(cr);
}

bool Button::handleEvent(const SDL_Event &event) {
  if (!visible || !enabled || loading)
    return false;

  if (event.type == SDL_MOUSEMOTION) {
    int mx = event.motion.x;
    int my = event.motion.y;
    hovered = containsPoint(mx, my);
    Animate.animate(&hoverAnim, hovered ? 1.0 : 0.0, 0.15);
  }

  if (event.type == SDL_MOUSEBUTTONDOWN &&
      event.button.button == SDL_BUTTON_LEFT) {
    int mx = event.button.x;
    int my = event.button.y;

    if (containsPoint(mx, my)) {
      pressed = true;
      Animate.animate(&pressAnim, 1.0, 0.08);
      return true;
    }
  }

  if (event.type == SDL_MOUSEBUTTONUP &&
      event.button.button == SDL_BUTTON_LEFT) {
    int mx = event.button.x;
    int my = event.button.y;

    bool wasPressed = pressed;
    pressed = false;
    Animate.animate(&pressAnim, 0.0, 0.15);

    if (wasPressed && containsPoint(mx, my) && onClick) {
      onClick();
      return true;
    }
  }

  // Keyboard activation
  if (focused && event.type == SDL_KEYDOWN) {
    if (event.key.keysym.sym == SDLK_RETURN ||
        event.key.keysym.sym == SDLK_SPACE) {
      Animate.animate(&pressAnim, 1.0, 0.08, Easing::outQuad,
                      [this]() { Animate.animate(&pressAnim, 0.0, 0.15); });
      if (onClick)
        onClick();
      return true;
    }
  }

  return Widget::handleEvent(event);
}

void Button::update(double dt) {
  Widget::update(dt);

  // Update loading animation
  if (loading) {
    loadingAngle += dt * 8; // Rotate ~1.3 turns per second
    if (loadingAngle > M_PI * 2) {
      loadingAngle -= M_PI * 2;
    }
  }
}

} // namespace LUI
