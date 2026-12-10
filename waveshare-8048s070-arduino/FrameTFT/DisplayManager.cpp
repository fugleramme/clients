#include "DisplayManager.h"


DisplayManager *DisplayManager::instance = nullptr;
DisplayManager Display;

DisplayManager::DisplayManager()
  : _bus(nullptr), _display(nullptr), _sdSPI(FSPI),
    _pngTargetX(0), _pngTargetY(0), _pngAlphaMode(false),
    _pngAlphaThreshold(128)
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

// Scale a line of srcW source pixels linearly to the 800 px display width.
void DisplayManager::scaleLine(uint16_t *dst, const uint16_t *src, int srcW) const
{
  for (int dx = 0; dx < LCD_WIDTH; ++dx)
  {
    uint32_t num = (uint32_t)dx * srcW;
    int x0 = num / LCD_WIDTH;
    int x1 = (x0 + 1 < srcW) ? x0 + 1 : x0;
    int f = (int)(((num % LCD_WIDTH) << 8) / LCD_WIDTH);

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

  // The frame page is 1152 px wide: scale the line instead of cropping it.
  if(!_pngAlphaMode && dstStart==0 && count>LCD_WIDTH)
  {
    scaleLine(_pngScaledBuffer,&_pngLineBuffer[0],count);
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
    x=(uint16_t)p[1]|((uint16_t)p[2]<<8); y=(uint16_t)p[3]|((uint16_t)p[4]<<8);
    touched=x<LCD_WIDTH&&y<LCD_HEIGHT; }}
  gt911WriteByte(GT911_REG_STATUS,0); return touched;
}
bool DisplayManager::wasPressed(uint16_t &x,uint16_t &y)
{
  bool now=getTouch(x,y); bool press=now&&!_touchWasDown; _touchWasDown=now; return press;
}
#endif

//---------------------------------------------------------------

void DisplayManager:: nativeReadRow(int y, int w, uint16_t* buffer) {
    if (_display == nullptr) return;

    // Get the direct pointer to the framebuffer from the Arduino_GFX library
    uint16_t* framebuffer = _display->getFramebuffer();
    
    if (framebuffer == nullptr) {
        Serial.println("Error: framebuffer is NULL!");
        return;
    }

    // Compute the start offset for the requested row 'y'
    // _display->width() returns 800 by default on this board
    int rowOffset = y * _display->width();
    
    // Copy the exact number of pixels (w) of this row into our buffer
    memcpy(buffer, &framebuffer[rowOffset], w * sizeof(uint16_t));
}

inline void convertRGB565toBGR888(uint16_t rgb565, uint8_t* bgr888) {
    uint8_t r = (rgb565 >> 11) & 0x1F;
    uint8_t g = (rgb565 >> 5) & 0x3F;
    uint8_t b = rgb565 & 0x1F;

    // Bit shifting/scaling to the real 8-bit color space (0-255)
    bgr888[0] = (b * 527 + 23) >> 6; // blue (BMP requires BGR order)
    bgr888[1] = (g * 259 + 33) >> 6; // green
    bgr888[2] = (r * 527 + 23) >> 6; // red
}

void DisplayManager::drawCircle(
    int16_t x,
    int16_t y,
    int16_t radius,
    uint16_t color)
{
   _display->drawCircle(x, y, radius, color);
}


/**
 * Creates a screenshot of the current display content and saves it as BMP.
 */
bool DisplayManager::saveScreenshotToSD(const char* filename) {
    if (_display == nullptr) return false;

    int w = _display->width();   // 800
    int h = _display->height();  // 480

    File file = SD.open(filename, FILE_WRITE);
    if (!file) {
        Serial.println("Error opening file on the SD card.");
        return false;
    }

// 1. Define the BMP header (standard 24-bit Windows bitmap)
    unsigned char bmpHeader[54] = {
        'B','M',             // signature
        0,0,0,0,             // total file size (computed below)
        0,0, 0,0,            // reserved
        54,0,0,0,            // offset to the pixel data
        40,0,0,0,            // header size
        0,0,0,0,             // width
        0,0,0,0,             // height
        1,0,                 // color planes (always 1)
        24,0,                // 24-bit color depth (RGB888)
        0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0 // metadata set to 0
    };

    // BMP requires row padding to multiples of 4 bytes
    int rowSize = (w * 3 + 3) & ~3; 
    long fileSize = 54 + (long)rowSize * h;

    // Fill the header with the exact values
    bmpHeader[2] = (unsigned char)(fileSize);
    bmpHeader[3] = (unsigned char)(fileSize >> 8);
    bmpHeader[4] = (unsigned char)(fileSize >> 16);
    bmpHeader[5] = (unsigned char)(fileSize >> 24);

    bmpHeader[18] = (unsigned char)(w);
    bmpHeader[19] = (unsigned char)(w >> 8);
    bmpHeader[20] = (unsigned char)(w >> 16);
    bmpHeader[21] = (unsigned char)(w >> 24);

    bmpHeader[22] = (unsigned char)(h);
    bmpHeader[23] = (unsigned char)(h >> 8);
    bmpHeader[24] = (unsigned char)(h >> 16);
    bmpHeader[25] = (unsigned char)(h >> 24);

    // Write the header to the file
    file.write(bmpHeader, 54);

    // 2. Allocate temporary row buffers in RAM (highly efficient)
    uint16_t* lineBuffer565 = (uint16_t*)malloc(w * sizeof(uint16_t));
    uint8_t* bmpRowBuffer = (uint8_t*)malloc(rowSize);

    if (!lineBuffer565 || !bmpRowBuffer) {
        Serial.println("Critical error: not enough RAM for the screenshot buffer!");
        if (lineBuffer565) free(lineBuffer565);
        if (bmpRowBuffer) free(bmpRowBuffer);
        file.close();
        return false;
    }

    // BMP files must be written from bottom to top (row h-1 down to 0)
    for (int y = h - 1; y >= 0; y--) {
        // Step A: get the row natively from the PSRAM graphics memory
        nativeReadRow(y, w, lineBuffer565);

        // Step B: convert the whole row from RGB565 (16-bit) to BGR888 (24-bit)
        for (int x = 0; x < w; x++) {
            convertRGB565toBGR888(lineBuffer565[x], &bmpRowBuffer[x * 3]);
        }

        // Step C: fill any padding bytes at the row end with 0
        for (int p = w * 3; p < rowSize; p++) {
            bmpRowBuffer[p] = 0;
        }

        // Step D: write the converted row to the SD card in blocks
        file.write(bmpRowBuffer, rowSize);
    }

    // Free the buffers and close the file
    free(lineBuffer565);
    free(bmpRowBuffer);
    file.close();
    
    Serial.println("Screenshot saved to SD successfully!");
    return true;
}



