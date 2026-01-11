#ifndef LUI_DOCK_H
#define LUI_DOCK_H

#include "../graphics/cairo_utils.h"
#include "widget.h"
#include <functional>
#include <string>
#include <vector>


namespace LUI {

struct DockItem {
  std::string name;
  std::string icon; // Single character
  Color color;
  bool isRunning = false;
  double hoverAnim = 0;
  double bounceAnim = 0;
  Image *iconImage = nullptr; // Optional SVG/PNG icon
};

class Dock : public Widget {
public:
  Dock();

  void addItem(const DockItem &item);
  void setItemRunning(int index, bool running);
  void bounceItem(int index);
  void clearItems();

  int getItemCount() const { return items.size(); }

  void draw(cairo_t *cr) override;
  bool handleEvent(const SDL_Event &event) override;
  void update(double dt) override;

  std::function<void(int)> onItemClicked;

private:
  std::vector<DockItem> items;
  int hoveredIndex = -1;
  double itemSize = 48;
  double itemSpacing = 8;
  double padding = 12;

  Rect getItemRect(int index);
  int getItemAtPosition(int x, int y);
};

// Top panel (menu bar style)
class TopPanel : public Widget {
public:
  TopPanel();

  void setSystemName(const std::string &name) { systemName = name; }
  void setShowClock(bool show) { showClock = show; }

  void draw(cairo_t *cr) override;
  bool handleEvent(const SDL_Event &event) override;
  void update(double dt) override;

  std::function<void()> onMenuClicked;
  std::function<void()> onSystemMenuClicked;

private:
  std::string systemName = "LumanovOS";
  bool showClock = true;
  std::string currentTime;
  double menuHoverAnim = 0;
  double systemMenuHoverAnim = 0;
  bool menuHovered = false;
  bool systemMenuHovered = false;

  void updateTime();
};

} // namespace LUI

#endif // LUI_DOCK_H
