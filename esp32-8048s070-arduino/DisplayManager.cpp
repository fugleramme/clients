#include "DisplayManager.h"


DisplayManager *DisplayManager::instance = nullptr;
DisplayManager Display;

DisplayManager::DisplayManager()
  : _bus(nullptr), _display(nullptr), _sdSPI(FSPI),
    _pngTargetX(0), _pngTargetY(0), _pngAlphaMode(false),
    _pngAlphaThreshold(128), _pngImgW(0), _pngImgH(0), _pngPortrait(false)
#if DISPLAY_USE_TOUCH
    , _touchInitialized(false), _touchWasDown(false)
#endif
{
  instance = this;

_bus = new Arduino_ESP32RGBPanel(
    PIN_DE, PIN_VSYNC, PIN_HSYNC, PIN_PCLK,
    PIN_R0, PIN_R1, PIN_R2, PIN_R3, PIN_R4,
    PIN_G0, PIN_G1, PIN_G2, PIN_G3, PIN_G4, PIN_G5,
    PIN_B0, PIN_B1, PIN_B2, PIN_B3, PIN_B4,
    HSYNC_POLARITY, HSYNC_FRONT_PORCH, HSYNC_PULSE_WIDTH, HSYNC_BACK_PORCH,
    VSYNC_POLARITY, VSYNC_FRONT_PORCH, VSYNC_PULSE_WIDTH, VSYNC_BACK_PORCH,
    PCLK_ACTIVE_NEG,
    PCLK_FREQUENCY,
    false,                  // useBigEndian
    0,                      // de_idle_high
    0,                      // pclk_idle_high
    BOUNCE_BUFFER_SIZE_PX   // the actual bounce buffer
);


  _display = new Arduino_RGB_Display(LCD_WIDTH, LCD_HEIGHT, _bus, 0, true);
}

bool DisplayManager::begin()
{
  Serial.println("Initializing display ...");
  pinMode(PIN_TFT_BL, OUTPUT);
  //ledcAttach(PIN_TFT_BL, 5000, 8);   // 5 kHz, 8 Bit
  backlight(0);                                        

  if (_display == nullptr || !_display->begin()) return false;
  _display->fillScreen(0x0000);
  return true;
}

bool DisplayManager::initSD()
{
  Serial.println("Initializing SD card ...");
  _sdSPI.begin(PIN_SD_SCK, PIN_SD_MISO, PIN_SD_MOSI, PIN_SD_CS);
  if (!SD.begin(PIN_SD_CS, _sdSPI, SD_FREQUENCY)) return false;
  
  if (SD.cardType() == CARD_NONE) return false;
  Serial.println("SD card detected");
  Serial.printf("Card size    : %.2f GB\n", SD.cardSize()/(1024.0*1024.0*1024.0));
  return true;
}

void  DisplayManager::backlight(int on){ 
  if (on > 0)
     digitalWrite(PIN_TFT_BL,HIGH);   
  else   
     digitalWrite(PIN_TFT_BL,LOW);

  //ledcWrite(PIN_TFT_BL, on);         // 0...255  
  } 


void DisplayManager::clear(uint16_t c){ _display->fillScreen(c); }
void DisplayManager::drawLine(int x1,int y1,int x2,int y2,uint16_t c){ _display->drawLine(x1,y1,x2,y2,c); }
void DisplayManager::drawRect(int x,int y,int w,int h,uint16_t c){ _display->drawRect(x,y,w,h,c); }
void DisplayManager::fillRect(int x,int y,int w,int h,uint16_t c){ _display->fillRect(x,y,w,h,c); }
void DisplayManager::drawText(int x,int y,const char *t,uint16_t fg,uint16_t bg,uint8_t s)
{
  if (!t) return;
  _display->setTextColor(fg,bg); _display->setTextSize(s);
  _display->setCursor(x,y); _display->print(t);
}
int DisplayManager::width() const { return _display ? _display->width() : 0; }
int DisplayManager::height() const { return _display ? _display->height() : 0; }
int DisplayManager::rotation() const { return _display ? _display->getRotation() : 0; }

// Copy a display region into a buffer and write it back (used to hide
// the button icon again without re-decoding the whole collage).
// The framebuffer layout is physical (stride LCD_WIDTH) regardless of
// rotation, while the rect is logical: map every pixel through the
// current rotation transform.
void DisplayManager::readPixels(int x, int y, int w, int h, uint16_t* buffer)
{
  if (!_display) return;
  uint16_t* fb = _display->getFramebuffer();
  if (!fb) return;
  switch (_display->getRotation())
  {
  case 1: // logical (x,y) -> physical (LCD_WIDTH-1-y, x)
    for (int row = 0; row < h; ++row)
      for (int col = 0; col < w; ++col)
        buffer[(long)row * w + col] =
            fb[(long)(x + col) * LCD_WIDTH + (LCD_WIDTH - 1 - (y + row))];
    break;
  case 3: // logical (x,y) -> physical (y, LCD_HEIGHT-1-x)
    for (int row = 0; row < h; ++row)
      for (int col = 0; col < w; ++col)
        buffer[(long)row * w + col] =
            fb[(long)(y + row) * LCD_WIDTH + (LCD_HEIGHT - 1 - (x + col))];
    break;
  default: // case 0
    for (int row = 0; row < h; ++row)
      memcpy(buffer + (long)row * w,
             fb + (long)(y + row) * LCD_WIDTH + x,
             w * sizeof(uint16_t));
    break;
  }
}

void DisplayManager::drawPixels(int x, int y, int w, int h, const uint16_t* buffer)
{
  if (!_display) return;
  for (int row = 0; row < h; ++row)
    _display->draw16bitRGBBitmap(x, y + row,
                                 (uint16_t*)(buffer + (long)row * w), w, 1);
}

bool DisplayManager::showPNG(const char *f,int x,int y)
{
  return openAndDecodePNG(f,x,y,false,128);
}

bool DisplayManager::showPNGAlpha(const char *f,int x,int y,uint8_t threshold)
{
  return openAndDecodePNG(f,x,y,true,threshold);
}

bool DisplayManager::openAndDecodePNG(const char *filename,
                                      int x,
                                      int y,
                                      bool alphaMode,
                                      uint8_t alphaThreshold)
{
  if (!filename || !filename[0] || !SD.exists(filename))
  {
    Serial.printf("PNG not found: %s\n",
                  filename ? filename : "(null)");
    return false;
  }

  _pngTargetX = x;
  _pngTargetY = y;
  _pngAlphaThreshold = alphaThreshold;

  int rc = _png.open(filename,
                     pngOpenCallback,
                     pngCloseCallback,
                     pngReadCallback,
                     pngSeekCallback,
                     pngDrawCallback);

  if (rc != PNG_SUCCESS)
  {
    return false;
  }

  /*
   * Orientation detection: the PNG itself says which way round it is.
   * A portrait page (height > width) is drawn rotated so it reads
   * upright on the turned board; a landscape page resets to rotation 0.
   * A fugleramme mode switch is therefore picked up automatically on
   * the next 200 fetch. Square images (the button icon) keep the
   * current rotation untouched.
   */
  _pngImgW = _png.getWidth();
  _pngImgH = _png.getHeight();

  // Line-buffer guard: a line wider than _pngLineBuffer would overflow
  // it during decoding. Reject such images instead of drawing them.
  constexpr int maxLineW = sizeof(_pngLineBuffer) / sizeof(_pngLineBuffer[0]);
  if (_pngImgW > maxLineW)
  {
    Serial.printf("PNG too wide: %d px > line buffer %d px - %s not drawn\n",
                  _pngImgW, maxLineW, filename);
    _png.close();
    return false;
  }

  if (_pngImgH > _pngImgW)
  {
    _display->setRotation(PORTRAIT_ROTATION);
    _pngPortrait = true;
  }
  else if (_pngImgW > _pngImgH)
  {
    _display->setRotation(0);
    _pngPortrait = false;
  }
  else
  {
    _pngPortrait = false;
  }

  /*
   * Adopt the requested alpha mode first.
   *
   * If showPNGAlpha() was called but the image is a plain 8-bit
   * RGB PNG without an alpha channel, switch automatically to
   * normal RGB rendering.
   */
  _pngAlphaMode = alphaMode;

  if (alphaMode)
  {
    const int type = _png.getPixelType();
    const int bpp  = _png.getBpp();

    const bool supportedAlpha =
        bpp == 8 &&
        (type == PNG_PIXEL_TRUECOLOR_ALPHA ||
         type == PNG_PIXEL_GRAY_ALPHA);

    if (!supportedAlpha)
    {
      const bool supportedRGB =
          bpp == 8 &&
          type == PNG_PIXEL_TRUECOLOR;

      if (supportedRGB)
      {
        _pngAlphaMode = false;
      }
      else
      {
        Serial.printf(
            "PNG ERROR: unsupported format "
            "(BPP=%d, type=%d)\n",
            bpp,
            type);

        _png.close();
        return false;
      }
    }
  }

  rc = _png.decode(nullptr, 0);

  _png.close();

  return rc == PNG_SUCCESS;
}




void *DisplayManager::pngOpenCallback(const char *filename,int32_t *size)
{
  if (!instance) return nullptr;
  instance->_pngFile=SD.open(filename,FILE_READ);
  if (!instance->_pngFile) return nullptr;
  *size=(int32_t)instance->_pngFile.size();
  return &instance->_pngFile;
}





void DisplayManager::pngCloseCallback(void *h){ if(h) static_cast<File*>(h)->close(); }
int32_t DisplayManager::pngReadCallback(PNGFILE *h,uint8_t *b,int32_t l)
{
  if(!h||!h->fHandle) return 0;
  return (int32_t)static_cast<File*>(h->fHandle)->read(b,l);
}
int32_t DisplayManager::pngSeekCallback(PNGFILE *h,int32_t p)
{
  if(!h||!h->fHandle) return -1;
  return static_cast<File*>(h->fHandle)->seek(p)?p:-1;
}
int DisplayManager::pngDrawCallback(PNGDRAW *d){ return instance?instance->drawPngLine(d):0; }

uint8_t DisplayManager::alphaAt(const PNGDRAW *draw,int x) const
{
  if (draw->iPixelType==PNG_PIXEL_TRUECOLOR_ALPHA) return draw->pPixels[x*4+3];
  if (draw->iPixelType==PNG_PIXEL_GRAY_ALPHA) return draw->pPixels[x*2+1];
  return 255;
}

// Scale a line of srcW source pixels linearly to dstW pixels.
void DisplayManager::scaleLine(uint16_t *dst, const uint16_t *src, int srcW, int dstW) const
{
  for (int dx = 0; dx < dstW; ++dx)
  {
    uint32_t num = (uint32_t)dx * srcW;
    int x0 = num / dstW;
    int x1 = (x0 + 1 < srcW) ? x0 + 1 : x0;
    int f = (int)(((num % dstW) << 8) / dstW);

    uint16_t c0 = src[x0];
    uint16_t c1 = src[x1];

    int r = (c0 >> 11) + ((((c1 >> 11) - (c0 >> 11)) * f) >> 8);
    int g = ((c0 >> 5) & 0x3F) + ((((c1 >> 5) & 0x3F) - ((c0 >> 5) & 0x3F)) * f >> 8);
    int b = (c0 & 0x1F) + ((((c1 & 0x1F) - (c0 & 0x1F)) * f) >> 8);

    dst[dx] = (uint16_t)((r << 11) | (g << 5) | b);
  }
}

int DisplayManager::drawPngLine(PNGDRAW *draw)
{
  if(!draw) return 0;
   // PNGdec 1.1.6 bug:
   // 0xFFFFFFFF causes a Guru Meditation on certain RGBA PNGs.
   // 0x0FFFFFFF renders identically without crashing.
  _png.getLineAsRGB565(draw,_pngLineBuffer,PNG_RGB565_LITTLE_ENDIAN,0x0FFFFFFF);  // background parameter 0xFFFFFFFF would crash.

  int dstY=_pngTargetY+draw->y;

  int srcStart=0;
  int dstStart=_pngTargetX;
  int count=draw->iWidth;
  uint16_t* line=_pngLineBuffer;

  if(_pngPortrait && !_pngAlphaMode)
  {
    // Rotated portrait page: the long side (1152) maps to the panel's
    // long side (800) with the same factor on both axes; each source
    // line (720 px) scales to 720*800/1152 = 500 logical px. The line is
    // centred on the 480 px wide logical display, cropping 20 px
    // (offset -10) - exactly analogous to the landscape y = -10 crop
    // that removes the page's 10 px paper margins. Rows map with the
    // same 800/1152 factor: dstY 0..799, exact fit, no vertical crop.
    int dstW=(count*LCD_WIDTH)/_pngImgH;
    scaleLine(_pngScaledBuffer,&_pngLineBuffer[0],count,dstW);
    line=_pngScaledBuffer;
    count=dstW;
    dstY=(draw->y*LCD_WIDTH)/_pngImgH;
    dstStart=(LCD_HEIGHT-dstW)/2;   // centred; negative => crop overflow
    // Letterbox: only for pages taller than 16:10, which fugleramme
    // does not produce - centre and fill the remainder black.
    if(dstStart>0) fillRect(0,dstY,dstStart,1,TFT_BLACK);
    if(dstStart+count<LCD_HEIGHT) fillRect(dstStart+count,dstY,LCD_HEIGHT-dstStart-count,1,TFT_BLACK);
  }
  // The frame page is 1152 px wide: scale the line instead of cropping it.
  else if(!_pngAlphaMode && dstStart==0 && count>LCD_WIDTH)
  {
    scaleLine(_pngScaledBuffer,&_pngLineBuffer[0],count,LCD_WIDTH);
    line=_pngScaledBuffer;
    // Use the same factor vertically, otherwise the 1152x720 page
    // gets distorted on 800x500 and the bottom part runs off the screen.
    dstY=_pngTargetY+(draw->y*LCD_WIDTH)/count;
    count=LCD_WIDTH;
  }

  if(dstY<0||dstY>=_display->height()) return 1;
  if(dstStart<0){ srcStart=-dstStart; count-=srcStart; dstStart=0; }
  if(dstStart+count>_display->width()) count=_display->width()-dstStart;
  if(count<=0) return 1;


  if(!_pngAlphaMode)
  {
    _display->draw16bitRGBBitmap(dstStart,dstY,&line[srcStart],count,1);
    return 1;
  }

  // Draw only contiguous visible sections.
  // This leaves the transparent background pixels unchanged.
  int end=srcStart+count;
  int x=srcStart;
  while(x<end)
  {
    while(x<end && alphaAt(draw,x)<_pngAlphaThreshold) ++x;
    int runStart=x;
    while(x<end && alphaAt(draw,x)>=_pngAlphaThreshold) ++x;
    int runLength=x-runStart;
    if(runLength>0)
    {
      int runDstX=dstStart+(runStart-srcStart);

      _display->draw16bitRGBBitmap(runDstX,dstY,&_pngLineBuffer[runStart],runLength,1);
    }
  }
  return 1;
}
#if DISPLAY_USE_TOUCH
bool DisplayManager::initTouch()
{
  Serial.println("Initializing GT911 ...");
  pinMode(TOUCH_RST,OUTPUT); pinMode(TOUCH_INT,INPUT);
  digitalWrite(TOUCH_RST,LOW); delay(20); digitalWrite(TOUCH_RST,HIGH); delay(100);
  Wire.begin(TOUCH_SDA,TOUCH_SCL); Wire.setClock(400000);
  Wire.beginTransmission(GT911_ADDR);
  if(Wire.endTransmission()!=0){ _touchInitialized=false; return false; }
  _touchInitialized=true; _touchWasDown=false;
  Serial.printf("GT911 found at 0x%02X\n",GT911_ADDR);
  return true;
}
bool DisplayManager::gt911Read(uint16_t r,uint8_t *d,size_t l)
{
  Wire.beginTransmission(GT911_ADDR); Wire.write((uint8_t)(r>>8)); Wire.write((uint8_t)r);
  if(Wire.endTransmission(false)!=0) return false;
  if(Wire.requestFrom(GT911_ADDR,(uint8_t)l)!=l) return false;
  for(size_t i=0;i<l;i++) d[i]=Wire.read();
  return true;
}
bool DisplayManager::gt911WriteByte(uint16_t r,uint8_t v)
{
  Wire.beginTransmission(GT911_ADDR); Wire.write((uint8_t)(r>>8)); Wire.write((uint8_t)r); Wire.write(v);
  return Wire.endTransmission()==0;
}
bool DisplayManager::getTouch(uint16_t &x,uint16_t &y)
{
  if(!_touchInitialized) return false;
  uint8_t status=0; if(!gt911Read(GT911_REG_STATUS,&status,1)) return false;
  if(!(status&0x80)) return false;
  uint8_t n=status&0x0F; bool touched=false;
  if(n>0&&n<=5){ uint8_t p[8]; if(gt911Read(GT911_REG_POINTS,p,8)){
    uint16_t px=(uint16_t)p[1]|((uint16_t)p[2]<<8);
    uint16_t py=(uint16_t)p[3]|((uint16_t)p[4]<<8);
    // GT911 reports physical panel coordinates; convert to logical.
    switch(_display->getRotation())
    {
      case 1: x=py;              y=LCD_WIDTH-1-px;  break;
      case 3: x=LCD_HEIGHT-1-py; y=px;              break;
      default: x=px; y=py;       break;
    }
    touched=x<_display->width()&&y<_display->height(); }}
  gt911WriteByte(GT911_REG_STATUS,0); return touched;
}
bool DisplayManager::wasPressed(uint16_t &x,uint16_t &y)
{
  bool now=getTouch(x,y); bool press=now&&!_touchWasDown; _touchWasDown=now; return press;
}
#endif

//---------------------------------------------------------------

void DisplayManager::drawCircle(
    int16_t x,
    int16_t y,
    int16_t radius,
    uint16_t color)
{
   _display->drawCircle(x, y, radius, color);
}
