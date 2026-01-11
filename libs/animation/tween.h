#ifndef LUI_TWEEN_H
#define LUI_TWEEN_H

#include <cmath>
#include <functional>

namespace LUI {

// Easing function type
using EasingFunc = std::function<double(double)>;

namespace Easing {

// Linear
inline double linear(double t) { return t; }

// Quadratic
inline double inQuad(double t) { return t * t; }
inline double outQuad(double t) { return t * (2 - t); }
inline double inOutQuad(double t) {
  return t < 0.5 ? 2 * t * t : -1 + (4 - 2 * t) * t;
}

// Cubic
inline double inCubic(double t) { return t * t * t; }
inline double outCubic(double t) {
  double t1 = t - 1;
  return t1 * t1 * t1 + 1;
}
inline double inOutCubic(double t) {
  return t < 0.5 ? 4 * t * t * t : (t - 1) * (2 * t - 2) * (2 * t - 2) + 1;
}

// Quartic
inline double inQuart(double t) { return t * t * t * t; }
inline double outQuart(double t) {
  double t1 = t - 1;
  return 1 - t1 * t1 * t1 * t1;
}
inline double inOutQuart(double t) {
  double t1 = t - 1;
  return t < 0.5 ? 8 * t * t * t * t : 1 - 8 * t1 * t1 * t1 * t1;
}

// Quintic
inline double inQuint(double t) { return t * t * t * t * t; }
inline double outQuint(double t) {
  double t1 = t - 1;
  return 1 + t1 * t1 * t1 * t1 * t1;
}
inline double inOutQuint(double t) {
  double t1 = t - 1;
  return t < 0.5 ? 16 * t * t * t * t * t : 1 + 16 * t1 * t1 * t1 * t1 * t1;
}

// Sine
inline double inSine(double t) { return 1 - cos(t * M_PI / 2); }
inline double outSine(double t) { return sin(t * M_PI / 2); }
inline double inOutSine(double t) { return -(cos(M_PI * t) - 1) / 2; }

// Exponential
inline double inExpo(double t) { return t == 0 ? 0 : pow(2, 10 * (t - 1)); }
inline double outExpo(double t) { return t == 1 ? 1 : 1 - pow(2, -10 * t); }
inline double inOutExpo(double t) {
  if (t == 0)
    return 0;
  if (t == 1)
    return 1;
  return t < 0.5 ? pow(2, 20 * t - 10) / 2 : (2 - pow(2, -20 * t + 10)) / 2;
}

// Circular
inline double inCirc(double t) { return 1 - sqrt(1 - t * t); }
inline double outCirc(double t) { return sqrt(1 - (t - 1) * (t - 1)); }
inline double inOutCirc(double t) {
  return t < 0.5 ? (1 - sqrt(1 - 4 * t * t)) / 2
                 : (sqrt(1 - pow(-2 * t + 2, 2)) + 1) / 2;
}

// Back (overshoot)
inline double inBack(double t, double s = 1.70158) {
  return t * t * ((s + 1) * t - s);
}
inline double outBack(double t, double s = 1.70158) {
  double t1 = t - 1;
  return t1 * t1 * ((s + 1) * t1 + s) + 1;
}
inline double inOutBack(double t, double s = 1.70158) {
  double s2 = s * 1.525;
  return t < 0.5 ? (pow(2 * t, 2) * ((s2 + 1) * 2 * t - s2)) / 2
                 : (pow(2 * t - 2, 2) * ((s2 + 1) * (t * 2 - 2) + s2) + 2) / 2;
}

// Elastic
inline double inElastic(double t) {
  if (t == 0)
    return 0;
  if (t == 1)
    return 1;
  return -pow(2, 10 * t - 10) * sin((t * 10 - 10.75) * (2 * M_PI / 3));
}
inline double outElastic(double t) {
  if (t == 0)
    return 0;
  if (t == 1)
    return 1;
  return pow(2, -10 * t) * sin((t * 10 - 0.75) * (2 * M_PI / 3)) + 1;
}
inline double inOutElastic(double t) {
  if (t == 0)
    return 0;
  if (t == 1)
    return 1;
  const double c5 = (2 * M_PI) / 4.5;
  return t < 0.5 ? -(pow(2, 20 * t - 10) * sin((20 * t - 11.125) * c5)) / 2
                 : (pow(2, -20 * t + 10) * sin((20 * t - 11.125) * c5)) / 2 + 1;
}

// Bounce
inline double outBounce(double t) {
  const double n1 = 7.5625;
  const double d1 = 2.75;

  if (t < 1 / d1) {
    return n1 * t * t;
  } else if (t < 2 / d1) {
    t -= 1.5 / d1;
    return n1 * t * t + 0.75;
  } else if (t < 2.5 / d1) {
    t -= 2.25 / d1;
    return n1 * t * t + 0.9375;
  } else {
    t -= 2.625 / d1;
    return n1 * t * t + 0.984375;
  }
}
inline double inBounce(double t) { return 1 - outBounce(1 - t); }
inline double inOutBounce(double t) {
  return t < 0.5 ? (1 - outBounce(1 - 2 * t)) / 2
                 : (1 + outBounce(2 * t - 1)) / 2;
}

} // namespace Easing

// Value interpolation
inline double lerp(double a, double b, double t) { return a + (b - a) * t; }

inline double clamp(double value, double min, double max) {
  return value < min ? min : (value > max ? max : value);
}

inline double map(double value, double inMin, double inMax, double outMin,
                  double outMax) {
  return (value - inMin) / (inMax - inMin) * (outMax - outMin) + outMin;
}

} // namespace LUI

#endif // LUI_TWEEN_H
