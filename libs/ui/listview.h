#ifndef LUI_LISTVIEW_H
#define LUI_LISTVIEW_H

#include "widget.h"
#include <functional>
#include <string>
#include <vector>


namespace LUI {

struct ListItem {
  std::string text;
  std::string icon; // Single character or emoji
  std::string subtext;
  Color iconColor;
  bool enabled = true;
  void *userData = nullptr;
};

class ListView : public Widget {
public:
  ListView();

  // Items
  void addItem(const ListItem &item);
  void addItem(const std::string &text, const std::string &icon = "");
  void removeItem(int index);
  void clearItems();

  const std::vector<ListItem> &getItems() const { return items; }
  int getItemCount() const { return items.size(); }

  // Selection
  void setSelectedIndex(int index);
  int getSelectedIndex() const { return selectedIndex; }
  ListItem *getSelectedItem();

  // Properties
  void setItemHeight(double height) { itemHeight = height; }
  void setShowIcons(bool show) { showIcons = show; }

  void draw(cairo_t *cr) override;
  bool handleEvent(const SDL_Event &event) override;
  void update(double dt) override;

  std::function<void(int)> onSelectionChanged;
  std::function<void(int)> onItemClicked;
  std::function<void(int)> onItemDoubleClicked;

private:
  std::vector<ListItem> items;
  int selectedIndex = -1;
  int hoveredIndex = -1;
  double scrollY = 0;
  double targetScrollY = 0;
  double itemHeight = 36;
  bool showIcons = true;

  int lastClickedIndex = -1;
  double lastClickTime = 0;

  int getItemAtPosition(int y);
  void ensureVisible(int index);
  double getContentHeight() const;
};

} // namespace LUI

#endif // LUI_LISTVIEW_H
