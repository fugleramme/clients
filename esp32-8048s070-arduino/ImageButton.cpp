#include "ImageButton.h"

ImageButton::ImageButton(
  int x,
  int y,
  int width,
  int height,
  const char *imageOn,
  int touchMargin
)
  : _x(x),
    _y(y),
    _width(width),
    _height(height),
    _touchMargin(touchMargin),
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
  // Hit rect = button rect grown by the touch margin on every side, so
  // the button is easy to tap without the icon moving.
  return
    touchX >= (_x - _touchMargin) &&
    touchX < (_x + _width + _touchMargin) &&
    touchY >= (_y - _touchMargin) &&
    touchY < (_y + _height + _touchMargin);
}
