#include "event.h"
#include <cstring>

namespace LUI {

// Static member initialization
const Uint8 *Input::keyState = nullptr;
Uint8 Input::prevKeyState[SDL_NUM_SCANCODES] = {0};
Uint32 Input::mouseState = 0;
Uint32 Input::prevMouseState = 0;
int Input::mX = 0;
int Input::mY = 0;
int Input::mDX = 0;
int Input::mDY = 0;
int Input::wX = 0;
int Input::wY = 0;

void EventHandler::processEvent(const SDL_Event &event) {
  switch (event.type) {
  case SDL_MOUSEBUTTONDOWN:
  case SDL_MOUSEBUTTONUP: {
    MouseEvent me;
    me.x = event.button.x;
    me.y = event.button.y;
    me.button = static_cast<MouseButton>(event.button.button);
    me.pressed = (event.type == SDL_MOUSEBUTTONDOWN);
    me.clicks = event.button.clicks;

    if (me.pressed && onMouseDown)
      onMouseDown(me);
    if (!me.pressed && onMouseUp)
      onMouseUp(me);
    break;
  }

  case SDL_MOUSEMOTION: {
    MouseEvent me;
    me.x = event.motion.x;
    me.y = event.motion.y;
    me.relX = event.motion.xrel;
    me.relY = event.motion.yrel;
    if (onMouseMove)
      onMouseMove(me);
    break;
  }

  case SDL_MOUSEWHEEL: {
    WheelEvent we;
    SDL_GetMouseState(&we.x, &we.y);
    we.scrollX = event.wheel.x;
    we.scrollY = event.wheel.y;
    if (onMouseWheel)
      onMouseWheel(we);
    break;
  }

  case SDL_KEYDOWN:
  case SDL_KEYUP: {
    KeyEvent ke;
    ke.key = event.key.keysym.sym;
    ke.scancode = event.key.keysym.scancode;
    ke.mod = event.key.keysym.mod;
    ke.pressed = (event.type == SDL_KEYDOWN);
    ke.repeat = event.key.repeat != 0;

    if (ke.pressed && onKeyDown)
      onKeyDown(ke);
    if (!ke.pressed && onKeyUp)
      onKeyUp(ke);
    break;
  }

  case SDL_TEXTINPUT: {
    TextEvent te;
    strncpy(te.text, event.text.text, sizeof(te.text) - 1);
    te.text[sizeof(te.text) - 1] = '\0';
    if (onTextInput)
      onTextInput(te);
    break;
  }
  }
}

bool EventHandler::isKeyDown(SDL_Keycode key) {
  const Uint8 *state = SDL_GetKeyboardState(nullptr);
  return state[SDL_GetScancodeFromKey(key)];
}

bool EventHandler::isMouseButtonDown(MouseButton button) {
  return SDL_GetMouseState(nullptr, nullptr) &
         SDL_BUTTON(static_cast<int>(button));
}

void EventHandler::getMousePosition(int &x, int &y) {
  SDL_GetMouseState(&x, &y);
}

int EventHandler::getMouseX() {
  int x, y;
  SDL_GetMouseState(&x, &y);
  return x;
}

int EventHandler::getMouseY() {
  int x, y;
  SDL_GetMouseState(&x, &y);
  return y;
}

// Input class implementation
void Input::update() {
  // Store previous state
  memcpy(prevKeyState, keyState ? keyState : SDL_GetKeyboardState(nullptr),
         SDL_NUM_SCANCODES);
  prevMouseState = mouseState;

  // Get current state
  keyState = SDL_GetKeyboardState(nullptr);

  int newX, newY;
  mouseState = SDL_GetMouseState(&newX, &newY);
  mDX = newX - mX;
  mDY = newY - mY;
  mX = newX;
  mY = newY;
}

void Input::handleEvent(const SDL_Event &event) {
  if (event.type == SDL_MOUSEWHEEL) {
    wX = event.wheel.x;
    wY = event.wheel.y;
  }
}

void Input::endFrame() {
  wX = 0;
  wY = 0;
}

bool Input::keyDown(SDL_Keycode key) {
  if (!keyState)
    return false;
  return keyState[SDL_GetScancodeFromKey(key)];
}

bool Input::keyPressed(SDL_Keycode key) {
  if (!keyState)
    return false;
  SDL_Scancode sc = SDL_GetScancodeFromKey(key);
  return keyState[sc] && !prevKeyState[sc];
}

bool Input::keyReleased(SDL_Keycode key) {
  if (!keyState)
    return false;
  SDL_Scancode sc = SDL_GetScancodeFromKey(key);
  return !keyState[sc] && prevKeyState[sc];
}

bool Input::mouseDown(MouseButton button) {
  return mouseState & SDL_BUTTON(static_cast<int>(button));
}

bool Input::mousePressed(MouseButton button) {
  Uint32 mask = SDL_BUTTON(static_cast<int>(button));
  return (mouseState & mask) && !(prevMouseState & mask);
}

bool Input::mouseReleased(MouseButton button) {
  Uint32 mask = SDL_BUTTON(static_cast<int>(button));
  return !(mouseState & mask) && (prevMouseState & mask);
}

int Input::mouseX() { return mX; }
int Input::mouseY() { return mY; }
int Input::mouseDeltaX() { return mDX; }
int Input::mouseDeltaY() { return mDY; }
int Input::wheelX() { return wX; }
int Input::wheelY() { return wY; }

} // namespace LUI
