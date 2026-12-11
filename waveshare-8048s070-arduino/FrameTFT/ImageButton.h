#pragma once

#include <Arduino.h>
#include "DisplayManager.h"

// Momentary touch button: shows its icon while pressed, the caller
// restores whatever was underneath afterwards.
class ImageButton
{
public:
  ImageButton(int x, int y, int width, int height, const char *imageOn);

  bool draw();
  bool contains(uint16_t touchX, uint16_t touchY) const;

private:
  int _x;
  int _y;
  int _width;
  int _height;

  const char *_imageOn;
};