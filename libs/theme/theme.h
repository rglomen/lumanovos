#ifndef LUI_THEME_H
#define LUI_THEME_H

#include "../core/renderer.h"
#include <string>

namespace LUI {

struct Theme {
  std::string name;
  bool isDark = true;

  // Background colors
  Color background;
  Color backgroundSecondary;
  Color backgroundTertiary;

  // Surface colors
  Color surface;
  Color surfaceHover;
  Color surfaceActive;

  // Text colors
  Color textPrimary;
  Color textSecondary;
  Color textTertiary;
  Color textDisabled;

  // Accent colors
  Color accent;
  Color accentHover;
  Color accentPressed;

  // Element colors
  Color border;
  Color borderFocused;
  Color separator;

  // Window colors
  Color windowHeader;
  Color windowHeaderActive;
  Color windowBg;
  Color closeButton;
  Color minimizeButton;
  Color maximizeButton;

  // Dock/Panel
  Color dockBg;
  Color panelBg;

  // Status colors
  Color success;
  Color warning;
  Color error;
  Color info;

  // Shadows
  double shadowOpacity = 0.3;
  double shadowBlur = 10;
  Color shadowColor;

  // Corners
  double cornerRadius = 8;
  double cornerRadiusSmall = 4;
  double cornerRadiusLarge = 12;
};

// Theme manager
class ThemeManager {
public:
  static ThemeManager &instance();

  void setTheme(const std::string &name);
  void setTheme(const Theme &theme);
  void toggleDarkMode();

  const Theme &current() const { return currentTheme; }
  Theme &current() { return currentTheme; }
  bool isDark() const { return currentTheme.isDark; }

  // Built-in themes
  static Theme createDarkTheme();
  static Theme createLightTheme();

private:
  ThemeManager();
  Theme currentTheme;
};

// Convenience macro
#define CurrentTheme LUI::ThemeManager::instance().current()

} // namespace LUI

#endif // LUI_THEME_H
