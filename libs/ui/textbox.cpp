#include "textbox.h"
#include "../animation/animator.h"
#include <algorithm>

namespace LUI {

TextBox::TextBox() {
  focusable = true;
  bounds = {0, 0, 200, 36};

  TextStyle style;
  style.fontSize = 14;
  style.fontFamily = "Sans";
  textLayout.setStyle(style);
}

void TextBox::setText(const std::string &newText) {
  text = newText;
  cursorPos = text.length();
  selectionStart = selectionEnd = -1;
  textLayout.setText(getDisplayText());
}

std::string TextBox::getDisplayText() const {
  if (isPassword) {
    return std::string(text.length(), '*');
  }
  return text;
}

void TextBox::selectAll() {
  selectionStart = 0;
  selectionEnd = text.length();
  cursorPos = text.length();
}

void TextBox::clearSelection() { selectionStart = selectionEnd = -1; }

void TextBox::draw(cairo_t *cr) {
  if (!visible)
    return;

  Rect rect = getAbsoluteBounds();
  const Theme &theme = CurrentTheme;

  // Background
  Color bgColor = Color::lerp(theme.background, theme.surface, 0.3);
  Renderer::fillRoundedRect(cr, rect, theme.cornerRadiusSmall, bgColor);

  // Border
  Color borderColor = focused
                          ? Color::lerp(theme.border, theme.accent, focusAnim)
                          : theme.border;
  Renderer::strokeRoundedRect(cr, rect, theme.cornerRadiusSmall, borderColor,
                              focused ? 2 : 1);

  // Clip text area
  Rect textRect = rect.inset(10);
  cairo_save(cr);
  cairo_rectangle(cr, textRect.x, textRect.y, textRect.width, textRect.height);
  cairo_clip(cr);

  double textX = textRect.x - scrollX;
  double textY = textRect.y + (textRect.height - 18) / 2;

  // Placeholder or text
  if (text.empty() && !focused) {
    TextStyle placeholderStyle;
    placeholderStyle.fontSize = 14;
    placeholderStyle.fontFamily = "Sans";
    placeholderStyle.color = theme.textTertiary;
    Fonts.drawText(cr, placeholder, textX, textY, placeholderStyle);
  } else {
    // Selection
    if (selectionStart >= 0 && selectionEnd >= 0 &&
        selectionStart != selectionEnd) {
      int minSel = std::min(selectionStart, selectionEnd);
      int maxSel = std::max(selectionStart, selectionEnd);

      textLayout.layout(cr);
      Rect startRect = textLayout.getCursorRect(minSel);
      Rect endRect = textLayout.getCursorRect(maxSel);

      Rect selRect = {textX + startRect.x, textY, endRect.x - startRect.x, 18};
      Renderer::fillRect(cr, selRect, theme.accent.withAlpha(0.3));
    }

    // Text
    TextStyle textStyle;
    textStyle.fontSize = 14;
    textStyle.fontFamily = "Sans";
    textStyle.color = theme.textPrimary;

    textLayout.setText(getDisplayText());
    textLayout.setStyle(textStyle);
    textLayout.draw(cr, textX, textY);

    // Cursor
    if (focused && cursorVisible) {
      textLayout.layout(cr);
      Rect cursorRect = textLayout.getCursorRect(cursorPos);

      Renderer::drawLine(cr, textX + cursorRect.x, textY, textX + cursorRect.x,
                         textY + 18, theme.accent, 2);
    }
  }

  cairo_restore(cr);
}

bool TextBox::handleEvent(const SDL_Event &event) {
  if (!visible || !enabled)
    return false;

  // Mouse click to focus and position cursor
  if (event.type == SDL_MOUSEBUTTONDOWN &&
      event.button.button == SDL_BUTTON_LEFT) {
    int mx = event.button.x;
    int my = event.button.y;

    if (containsPoint(mx, my)) {
      focus();

      // Position cursor based on click
      Rect rect = getAbsoluteBounds();
      double localX = mx - rect.x - 10 + scrollX;
      cursorPos = textLayout.getIndexAtPosition(localX, 5);
      clearSelection();

      return true;
    }
  }

  // Text input
  if (focused && event.type == SDL_TEXTINPUT && !readOnly) {
    insertText(event.text.text);
    return true;
  }

  // Key events
  if (focused && event.type == SDL_KEYDOWN) {
    SDL_Keycode key = event.key.keysym.sym;
    bool ctrl = event.key.keysym.mod & KMOD_CTRL;
    bool shift = event.key.keysym.mod & KMOD_SHIFT;

    switch (key) {
    case SDLK_LEFT:
      moveCursor(-1, shift);
      return true;
    case SDLK_RIGHT:
      moveCursor(1, shift);
      return true;
    case SDLK_HOME:
      cursorPos = 0;
      if (!shift)
        clearSelection();
      return true;
    case SDLK_END:
      cursorPos = text.length();
      if (!shift)
        clearSelection();
      return true;
    case SDLK_BACKSPACE:
      if (!readOnly) {
        if (selectionStart >= 0 && selectionStart != selectionEnd) {
          deleteSelection();
        } else {
          deleteChar(false);
        }
      }
      return true;
    case SDLK_DELETE:
      if (!readOnly) {
        if (selectionStart >= 0 && selectionStart != selectionEnd) {
          deleteSelection();
        } else {
          deleteChar(true);
        }
      }
      return true;
    case SDLK_RETURN:
      if (onEnter)
        onEnter();
      return true;
    case SDLK_a:
      if (ctrl) {
        selectAll();
        return true;
      }
      break;
    case SDLK_c:
      if (ctrl && selectionStart >= 0) {
        int minSel = std::min(selectionStart, selectionEnd);
        int maxSel = std::max(selectionStart, selectionEnd);
        std::string selected = text.substr(minSel, maxSel - minSel);
        SDL_SetClipboardText(selected.c_str());
        return true;
      }
      break;
    case SDLK_v:
      if (ctrl && !readOnly && SDL_HasClipboardText()) {
        char *clipText = SDL_GetClipboardText();
        if (clipText) {
          insertText(clipText);
          SDL_free(clipText);
        }
        return true;
      }
      break;
    case SDLK_x:
      if (ctrl && selectionStart >= 0 && !readOnly) {
        int minSel = std::min(selectionStart, selectionEnd);
        int maxSel = std::max(selectionStart, selectionEnd);
        std::string selected = text.substr(minSel, maxSel - minSel);
        SDL_SetClipboardText(selected.c_str());
        deleteSelection();
        return true;
      }
      break;
    }
  }

  return Widget::handleEvent(event);
}

void TextBox::update(double dt) {
  Widget::update(dt);

  // Cursor blink
  cursorBlink += dt;
  if (cursorBlink > 0.5) {
    cursorBlink = 0;
    cursorVisible = !cursorVisible;
  }

  // Reset blink on any action
  if (focused) {
    cursorVisible = true;
  }
}

void TextBox::insertText(const std::string &str) {
  if (selectionStart >= 0 && selectionStart != selectionEnd) {
    deleteSelection();
  }

  if (maxLength > 0 && (int)(text.length() + str.length()) > maxLength) {
    return;
  }

  text.insert(cursorPos, str);
  cursorPos += str.length();
  textLayout.setText(getDisplayText());
  updateScroll();

  if (onTextChanged)
    onTextChanged(text);
}

void TextBox::deleteSelection() {
  if (selectionStart < 0 || selectionStart == selectionEnd)
    return;

  int minSel = std::min(selectionStart, selectionEnd);
  int maxSel = std::max(selectionStart, selectionEnd);

  text.erase(minSel, maxSel - minSel);
  cursorPos = minSel;
  clearSelection();
  textLayout.setText(getDisplayText());
  updateScroll();

  if (onTextChanged)
    onTextChanged(text);
}

void TextBox::deleteChar(bool forward) {
  if (text.empty())
    return;

  if (forward) {
    if (cursorPos < (int)text.length()) {
      text.erase(cursorPos, 1);
    }
  } else {
    if (cursorPos > 0) {
      cursorPos--;
      text.erase(cursorPos, 1);
    }
  }

  textLayout.setText(getDisplayText());
  updateScroll();

  if (onTextChanged)
    onTextChanged(text);
}

void TextBox::moveCursor(int delta, bool selecting) {
  int newPos = cursorPos + delta;
  newPos = std::max(0, std::min((int)text.length(), newPos));

  if (selecting) {
    if (selectionStart < 0) {
      selectionStart = cursorPos;
    }
    selectionEnd = newPos;
  } else {
    clearSelection();
  }

  cursorPos = newPos;
  updateScroll();
  cursorBlink = 0;
  cursorVisible = true;
}

void TextBox::updateScroll() {
  Rect rect = getAbsoluteBounds();
  double textWidth = rect.width - 20;

  textLayout.layout(nullptr); // This is a hack, should have cached cairo_t
  double cursorX = textLayout.getCursorRect(cursorPos).x;

  if (cursorX - scrollX > textWidth) {
    scrollX = cursorX - textWidth + 10;
  } else if (cursorX - scrollX < 0) {
    scrollX = std::max(0.0, cursorX - 10);
  }
}

} // namespace LUI
