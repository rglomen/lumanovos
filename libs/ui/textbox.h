#ifndef LUI_TEXTBOX_H
#define LUI_TEXTBOX_H

#include "../text/text_layout.h"
#include "widget.h"
#include <string>


namespace LUI {

class TextBox : public Widget {
public:
  TextBox();

  void setText(const std::string &text);
  std::string getText() const { return text; }

  void setPlaceholder(const std::string &placeholder) {
    this->placeholder = placeholder;
  }
  void setPassword(bool password) { isPassword = password; }
  void setMaxLength(int maxLen) { maxLength = maxLen; }
  void setReadOnly(bool readOnly) { this->readOnly = readOnly; }

  void selectAll();
  void clearSelection();

  void draw(cairo_t *cr) override;
  bool handleEvent(const SDL_Event &event) override;
  void update(double dt) override;

  std::function<void(const std::string &)> onTextChanged;
  std::function<void()> onEnter;

private:
  std::string text;
  std::string placeholder;

  int cursorPos = 0;
  int selectionStart = -1;
  int selectionEnd = -1;
  bool isPassword = false;
  bool readOnly = false;
  int maxLength = -1;

  double cursorBlink = 0;
  bool cursorVisible = true;
  double scrollX = 0;

  TextLayout textLayout;

  std::string getDisplayText() const;
  void insertText(const std::string &str);
  void deleteSelection();
  void deleteChar(bool forward);
  void moveCursor(int delta, bool selecting = false);
  void updateScroll();
};

} // namespace LUI

#endif // LUI_TEXTBOX_H
