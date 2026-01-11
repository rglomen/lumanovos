#ifndef LUI_SLIDER_H
#define LUI_SLIDER_H

#include "widget.h"
#include <functional>

namespace LUI {

class Slider : public Widget {
public:
  Slider();

  void setValue(double value);
  double getValue() const { return value; }

  void setRange(double min, double max);
  void setStep(double step) { this->step = step; }

  void setShowValue(bool show) { showValue = show; }
  void setVertical(bool vertical) { isVertical = vertical; }

  void draw(cairo_t *cr) override;
  bool handleEvent(const SDL_Event &event) override;

  std::function<void(double)> onValueChanged;

private:
  double value = 0;
  double minValue = 0;
  double maxValue = 100;
  double step = 1;
  bool showValue = false;
  bool isVertical = false;
  bool dragging = false;

  double thumbAnim = 0;

  double getThumbPosition() const;
  double valueFromPosition(double pos) const;
  void updateValueFromMouse(int x, int y);
};

} // namespace LUI

#endif // LUI_SLIDER_H
