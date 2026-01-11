#ifndef LUI_ANIMATOR_H
#define LUI_ANIMATOR_H

#include "tween.h"
#include <functional>
#include <map>
#include <string>
#include <vector>


namespace LUI {

// Single animation tween
struct Tween {
  double *target; // Pointer to value being animated
  double startValue;
  double endValue;
  double duration; // In seconds
  double elapsed = 0;
  EasingFunc easing = Easing::outQuad;
  std::function<void()> onComplete;
  bool completed = false;
  std::string id;
};

// Animation group for sequenced animations
class AnimationGroup {
public:
  void add(Tween tween);
  void addDelay(double seconds);
  void update(double dt);
  bool isComplete() const;
  void reset();

private:
  std::vector<Tween> tweens;
  size_t currentIndex = 0;
  double delayRemaining = 0;
};

// Main animator class
class Animator {
public:
  static Animator &instance();

  // Simple value animation
  void animate(double *value, double target, double duration,
               EasingFunc easing = Easing::outQuad,
               std::function<void()> onComplete = nullptr);

  // Named animation (can be cancelled by ID)
  void animate(const std::string &id, double *value, double target,
               double duration, EasingFunc easing = Easing::outQuad,
               std::function<void()> onComplete = nullptr);

  // Stop animation
  void stop(const std::string &id);
  void stopAll();
  void stopAllFor(double *value);

  // Check if animating
  bool isAnimating(const std::string &id) const;
  bool isAnimating(double *value) const;

  // Update all animations (call every frame)
  void update(double dt);

  // Animation groups
  AnimationGroup &createGroup(const std::string &name);
  void removeGroup(const std::string &name);

private:
  Animator() = default;
  std::vector<Tween> tweens;
  std::map<std::string, AnimationGroup> groups;
};

// Spring physics animation
class SpringAnimation {
public:
  SpringAnimation(double stiffness = 100, double damping = 10, double mass = 1);

  void setTarget(double target);
  void update(double dt);

  double getValue() const { return value; }
  bool isAtRest() const;

  double stiffness;
  double damping;
  double mass;

private:
  double value = 0;
  double velocity = 0;
  double targetValue = 0;
};

// Convenience macros
#define Animate LUI::Animator::instance()

} // namespace LUI

#endif // LUI_ANIMATOR_H
