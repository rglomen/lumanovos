#ifndef LUI_WIDGET_H
#define LUI_WIDGET_H

#include "../core/event.h"
#include "../core/renderer.h"
#include "../theme/theme.h"
#include <SDL2/SDL.h>
#include <cairo/cairo.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>


namespace LUI {

// Forward declarations
class Widget;
using WidgetPtr = std::shared_ptr<Widget>;

// Widget base class
class Widget {
public:
  Widget();
  virtual ~Widget() = default;

  // Core properties
  void setBounds(const Rect &bounds);
  Rect getBounds() const { return bounds; }
  Rect getAbsoluteBounds() const;

  void setVisible(bool visible) { this->visible = visible; }
  bool isVisible() const { return visible; }

  void setEnabled(bool enabled) { this->enabled = enabled; }
  bool isEnabled() const { return enabled; }

  void setOpacity(double opacity) { this->opacity = opacity; }
  double getOpacity() const { return opacity; }

  // Hierarchy
  void setParent(Widget *parent) { this->parent = parent; }
  Widget *getParent() const { return parent; }

  void addChild(WidgetPtr child);
  void removeChild(WidgetPtr child);
  void clearChildren();
  const std::vector<WidgetPtr> &getChildren() const { return children; }

  // Focus
  void setFocusable(bool focusable) { this->focusable = focusable; }
  bool isFocusable() const { return focusable; }
  void focus();
  void blur();
  bool isFocused() const { return focused; }

  // Core methods
  virtual void draw(cairo_t *cr);
  virtual bool handleEvent(const SDL_Event &event);
  virtual void update(double dt);

  // Layout
  virtual void layout();
  void setNeedsLayout() { needsLayout = true; }

  // Event callbacks
  std::function<void()> onClick;
  std::function<void()> onHover;
  std::function<void()> onFocus;
  std::function<void()> onBlur;

  // ID for debugging
  void setId(const std::string &id) { this->id = id; }
  std::string getId() const { return id; }

protected:
  Rect bounds;
  Widget *parent = nullptr;
  std::vector<WidgetPtr> children;

  bool visible = true;
  bool enabled = true;
  bool focused = false;
  bool focusable = false;
  bool hovered = false;
  bool needsLayout = true;

  double opacity = 1.0;
  std::string id;

  // Animation values
  double hoverAnim = 0;
  double pressAnim = 0;
  double focusAnim = 0;

  // Protected helpers
  bool containsPoint(double x, double y) const;
  void drawChildren(cairo_t *cr);
  bool handleEventChildren(const SDL_Event &event);
};

// Container widget - for layout purposes
class Container : public Widget {
public:
  enum class Layout {
    None,      // Manual positioning
    Vertical,  // Stack vertically
    Horizontal // Stack horizontally
  };

  Container();

  void setLayout(Layout layout) { this->layoutType = layout; }
  void setSpacing(double spacing) { this->spacing = spacing; }
  void setPadding(double padding) { this->padding = padding; }

  void draw(cairo_t *cr) override;
  void layout() override;

protected:
  Layout layoutType = Layout::None;
  double spacing = 8;
  double padding = 0;
};

// Global focus management
class FocusManager {
public:
  static FocusManager &instance();

  void setFocus(Widget *widget);
  Widget *getFocusedWidget() const { return focusedWidget; }
  void clearFocus();

  void handleTabNavigation(bool reverse = false);
  void registerWidget(Widget *widget);
  void unregisterWidget(Widget *widget);

private:
  FocusManager() = default;
  Widget *focusedWidget = nullptr;
  std::vector<Widget *> focusableWidgets;
};

} // namespace LUI

#endif // LUI_WIDGET_H
