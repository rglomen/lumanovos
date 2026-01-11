#ifndef LUI_EVENT_H
#define LUI_EVENT_H

#include <SDL2/SDL.h>
#include <functional>
#include <vector>

namespace LUI {

// Mouse button types
enum class MouseButton {
  Left = SDL_BUTTON_LEFT,
  Middle = SDL_BUTTON_MIDDLE,
  Right = SDL_BUTTON_RIGHT
};

// Key modifier flags
enum class KeyMod {
  None = 0,
  Shift = KMOD_SHIFT,
  Ctrl = KMOD_CTRL,
  Alt = KMOD_ALT
};

// Event data structures
struct MouseEvent {
  int x, y;
  int relX, relY;
  MouseButton button;
  bool pressed;
  int clicks;
};

struct KeyEvent {
  SDL_Keycode key;
  SDL_Scancode scancode;
  Uint16 mod;
  bool pressed;
  bool repeat;
};

struct TextEvent {
  char text[32];
};

struct WheelEvent {
  int x, y;
  int scrollX, scrollY;
};

// Event handler class
class EventHandler {
public:
  // Mouse events
  std::function<void(const MouseEvent &)> onMouseDown;
  std::function<void(const MouseEvent &)> onMouseUp;
  std::function<void(const MouseEvent &)> onMouseMove;
  std::function<void(const WheelEvent &)> onMouseWheel;

  // Keyboard events
  std::function<void(const KeyEvent &)> onKeyDown;
  std::function<void(const KeyEvent &)> onKeyUp;
  std::function<void(const TextEvent &)> onTextInput;

  // Process SDL event
  void processEvent(const SDL_Event &event);

  // Input state
  static bool isKeyDown(SDL_Keycode key);
  static bool isMouseButtonDown(MouseButton button);
  static void getMousePosition(int &x, int &y);
  static int getMouseX();
  static int getMouseY();
};

// Global input state
class Input {
public:
  static void update();

  static bool keyDown(SDL_Keycode key);
  static bool keyPressed(SDL_Keycode key);
  static bool keyReleased(SDL_Keycode key);

  static bool mouseDown(MouseButton button);
  static bool mousePressed(MouseButton button);
  static bool mouseReleased(MouseButton button);

  static int mouseX();
  static int mouseY();
  static int mouseDeltaX();
  static int mouseDeltaY();
  static int wheelX();
  static int wheelY();

  // Internal
  static void handleEvent(const SDL_Event &event);
  static void endFrame();

private:
  static const Uint8 *keyState;
  static Uint8 prevKeyState[SDL_NUM_SCANCODES];
  static Uint32 mouseState;
  static Uint32 prevMouseState;
  static int mX, mY, mDX, mDY, wX, wY;
};

} // namespace LUI

#endif // LUI_EVENT_H
