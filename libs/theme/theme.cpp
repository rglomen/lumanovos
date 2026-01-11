#include "theme.h"

namespace LUI {

ThemeManager &ThemeManager::instance() {
  static ThemeManager instance;
  return instance;
}

ThemeManager::ThemeManager() { currentTheme = createDarkTheme(); }

void ThemeManager::setTheme(const std::string &name) {
  if (name == "dark") {
    currentTheme = createDarkTheme();
  } else if (name == "light") {
    currentTheme = createLightTheme();
  }
}

void ThemeManager::setTheme(const Theme &theme) { currentTheme = theme; }

void ThemeManager::toggleDarkMode() {
  if (currentTheme.isDark) {
    currentTheme = createLightTheme();
  } else {
    currentTheme = createDarkTheme();
  }
}

Theme ThemeManager::createDarkTheme() {
  Theme theme;
  theme.name = "Dark";
  theme.isDark = true;

  // Background colors - Deep dark with subtle blue tint
  theme.background = Color(18, 18, 22);
  theme.backgroundSecondary = Color(28, 28, 32);
  theme.backgroundTertiary = Color(38, 38, 42);

  // Surface colors
  theme.surface = Color(44, 44, 50);
  theme.surfaceHover = Color(54, 54, 60);
  theme.surfaceActive = Color(64, 64, 70);

  // Text colors
  theme.textPrimary = Color(255, 255, 255);
  theme.textSecondary = Color(174, 174, 180);
  theme.textTertiary = Color(120, 120, 128);
  theme.textDisabled = Color(80, 80, 88);

  // Accent - Modern blue
  theme.accent = Color(0, 122, 255);
  theme.accentHover = Color(30, 142, 255);
  theme.accentPressed = Color(0, 100, 220);

  // Borders
  theme.border = Color(58, 58, 64);
  theme.borderFocused = Color(0, 122, 255);
  theme.separator = Color(48, 48, 54);

  // Window
  theme.windowHeader = Color(38, 38, 42);
  theme.windowHeaderActive = Color(48, 48, 54);
  theme.windowBg = Color(28, 28, 32);
  theme.closeButton = Color(255, 95, 87);
  theme.minimizeButton = Color(255, 189, 46);
  theme.maximizeButton = Color(40, 201, 64);

  // Dock/Panel
  theme.dockBg = Color(28, 28, 32, 0.9 * 255);
  theme.panelBg = Color(24, 24, 28, 0.95 * 255);

  // Status
  theme.success = Color(52, 199, 89);
  theme.warning = Color(255, 159, 0);
  theme.error = Color(255, 69, 58);
  theme.info = Color(90, 200, 250);

  // Shadows
  theme.shadowOpacity = 0.4;
  theme.shadowBlur = 15;
  theme.shadowColor = Color(0, 0, 0, 0.5 * 255);

  // Corners
  theme.cornerRadius = 10;
  theme.cornerRadiusSmall = 6;
  theme.cornerRadiusLarge = 16;

  return theme;
}

Theme ThemeManager::createLightTheme() {
  Theme theme;
  theme.name = "Light";
  theme.isDark = false;

  // Background colors
  theme.background = Color(242, 242, 247);
  theme.backgroundSecondary = Color(255, 255, 255);
  theme.backgroundTertiary = Color(232, 232, 237);

  // Surface colors
  theme.surface = Color(255, 255, 255);
  theme.surfaceHover = Color(242, 242, 247);
  theme.surfaceActive = Color(232, 232, 237);

  // Text colors
  theme.textPrimary = Color(0, 0, 0);
  theme.textSecondary = Color(60, 60, 67);
  theme.textTertiary = Color(142, 142, 147);
  theme.textDisabled = Color(180, 180, 190);

  // Accent - Vibrant blue
  theme.accent = Color(0, 122, 255);
  theme.accentHover = Color(0, 110, 240);
  theme.accentPressed = Color(0, 90, 210);

  // Borders
  theme.border = Color(200, 200, 205);
  theme.borderFocused = Color(0, 122, 255);
  theme.separator = Color(220, 220, 225);

  // Window
  theme.windowHeader = Color(248, 248, 248);
  theme.windowHeaderActive = Color(255, 255, 255);
  theme.windowBg = Color(255, 255, 255);
  theme.closeButton = Color(255, 95, 87);
  theme.minimizeButton = Color(255, 189, 46);
  theme.maximizeButton = Color(40, 201, 64);

  // Dock/Panel
  theme.dockBg = Color(255, 255, 255, 0.95 * 255);
  theme.panelBg = Color(248, 248, 248, 0.98 * 255);

  // Status
  theme.success = Color(52, 199, 89);
  theme.warning = Color(255, 159, 0);
  theme.error = Color(255, 59, 48);
  theme.info = Color(0, 122, 255);

  // Shadows
  theme.shadowOpacity = 0.15;
  theme.shadowBlur = 12;
  theme.shadowColor = Color(0, 0, 0, 0.2 * 255);

  // Corners
  theme.cornerRadius = 10;
  theme.cornerRadiusSmall = 6;
  theme.cornerRadiusLarge = 16;

  return theme;
}

} // namespace LUI
