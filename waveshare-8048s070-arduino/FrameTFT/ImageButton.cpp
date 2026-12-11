#include "ImageButton.h"

ImageButton::ImageButton(
  int x,
  int y,
  int width,
  int height,
  const char *imageOn
)
  : _x(x),
    _y(y),
    _width(width),
    _height(height),
    _imageOn(imageOn)
{
}

bool ImageButton::draw()
{
  if (_imageOn == nullptr || _imageOn[0] == '\0')
  {
    Serial.println("ImageButton: invalid file name");
    return false;
  }

  return Display.showPNGAlpha(_imageOn, _x, _y);
}

bool ImageButton::contains(uint16_t touchX, uint16_t touchY) const
{
  return
    touchX >= _x &&
    touchX < (_x + _width) &&
    touchY >= _y &&
    touchY < (_y + _height);
}