#include "animator.h"
#include <algorithm>
#include <cmath>

namespace LUI {

Animator &Animator::instance() {
  static Animator instance;
  return instance;
}

void Animator::animate(double *value, double target, double duration,
                       EasingFunc easing, std::function<void()> onComplete) {
  // Remove any existing animation for this value
  stopAllFor(value);

  Tween tween;
  tween.target = value;
  tween.startValue = *value;
  tween.endValue = target;
  tween.duration = duration;
  tween.easing = easing;
  tween.onComplete = onComplete;

  tweens.push_back(tween);
}

void Animator::animate(const std::string &id, double *value, double target,
                       double duration, EasingFunc easing,
                       std::function<void()> onComplete) {
  // Stop existing animation with same ID
  stop(id);

  Tween tween;
  tween.id = id;
  tween.target = value;
  tween.startValue = *value;
  tween.endValue = target;
  tween.duration = duration;
  tween.easing = easing;
  tween.onComplete = onComplete;

  tweens.push_back(tween);
}

void Animator::stop(const std::string &id) {
  tweens.erase(std::remove_if(tweens.begin(), tweens.end(),
                              [&id](const Tween &t) { return t.id == id; }),
               tweens.end());
}

void Animator::stopAll() { tweens.clear(); }

void Animator::stopAllFor(double *value) {
  tweens.erase(
      std::remove_if(tweens.begin(), tweens.end(),
                     [value](const Tween &t) { return t.target == value; }),
      tweens.end());
}

bool Animator::isAnimating(const std::string &id) const {
  return std::any_of(tweens.begin(), tweens.end(),
                     [&id](const Tween &t) { return t.id == id; });
}

bool Animator::isAnimating(double *value) const {
  return std::any_of(tweens.begin(), tweens.end(),
                     [value](const Tween &t) { return t.target == value; });
}

void Animator::update(double dt) {
  for (auto &tween : tweens) {
    if (tween.completed)
      continue;

    tween.elapsed += dt;

    if (tween.elapsed >= tween.duration) {
      // Animation complete
      *tween.target = tween.endValue;
      tween.completed = true;
      if (tween.onComplete) {
        tween.onComplete();
      }
    } else {
      // Interpolate
      double t = tween.elapsed / tween.duration;
      double easedT = tween.easing(t);
      *tween.target = lerp(tween.startValue, tween.endValue, easedT);
    }
  }

  // Remove completed animations
  tweens.erase(std::remove_if(tweens.begin(), tweens.end(),
                              [](const Tween &t) { return t.completed; }),
               tweens.end());

  // Update animation groups
  for (auto &pair : groups) {
    pair.second.update(dt);
  }
}

AnimationGroup &Animator::createGroup(const std::string &name) {
  return groups[name];
}

void Animator::removeGroup(const std::string &name) { groups.erase(name); }

// AnimationGroup implementation
void AnimationGroup::add(Tween tween) { tweens.push_back(tween); }

void AnimationGroup::addDelay(double seconds) {
  Tween delayTween;
  delayTween.duration = seconds;
  delayTween.target = nullptr;
  tweens.push_back(delayTween);
}

void AnimationGroup::update(double dt) {
  if (currentIndex >= tweens.size())
    return;

  if (delayRemaining > 0) {
    delayRemaining -= dt;
    return;
  }

  Tween &current = tweens[currentIndex];

  if (current.target == nullptr) {
    // This is a delay
    delayRemaining = current.duration;
    currentIndex++;
    return;
  }

  if (!current.completed) {
    current.elapsed += dt;

    if (current.elapsed >= current.duration) {
      *current.target = current.endValue;
      current.completed = true;
      if (current.onComplete) {
        current.onComplete();
      }
      currentIndex++;
    } else {
      double t = current.elapsed / current.duration;
      double easedT = current.easing(t);
      *current.target = lerp(current.startValue, current.endValue, easedT);
    }
  }
}

bool AnimationGroup::isComplete() const {
  return currentIndex >= tweens.size();
}

void AnimationGroup::reset() {
  currentIndex = 0;
  delayRemaining = 0;
  for (auto &tween : tweens) {
    tween.elapsed = 0;
    tween.completed = false;
  }
}

// SpringAnimation implementation
SpringAnimation::SpringAnimation(double stiffness, double damping, double mass)
    : stiffness(stiffness), damping(damping), mass(mass) {}

void SpringAnimation::setTarget(double target) { targetValue = target; }

void SpringAnimation::update(double dt) {
  // Spring physics: F = -kx - cv
  double displacement = value - targetValue;
  double springForce = -stiffness * displacement;
  double dampingForce = -damping * velocity;
  double acceleration = (springForce + dampingForce) / mass;

  velocity += acceleration * dt;
  value += velocity * dt;
}

bool SpringAnimation::isAtRest() const {
  const double threshold = 0.001;
  return std::abs(value - targetValue) < threshold &&
         std::abs(velocity) < threshold;
}

} // namespace LUI
