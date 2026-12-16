#pragma once

#include <Arduino.h>
#include "DisplayManager.h"

// Momentary touch button: shows its icon while pressed, the caller
// restores whatever was underneath afterwards.
class ImageButton
{
public:
  // touchMargin grows the hit rect on every side without moving the icon.
  ImageButton(int x, int y, int width, int height, const char *imageOn,
             int touchMargin = 0);

  bool draw();
  bool contains(uint16_t touchX, uint16_t touchY) const;

  // Move the button; the hit rect follows.
  void setPos(int x, int y) { _x = x; _y = y; }

private:
  int _x;
  int _y;
  int _width;
  int _height;
  int _touchMargin;

  const char *_imageOn;
};
