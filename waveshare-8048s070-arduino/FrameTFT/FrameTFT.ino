#include <WiFi.h>
#include <HTTPClient.h>
#include "DisplayManager.h"
#include "SystemTools.h"
#include "ImageButton.h"

#include "ConfigManager.h"


String mac;
int dy;
char szTemp[300];

const unsigned long FETCH_INTERVAL_MS = 30000;
const int MAX_SAVED_COLLAGES = 50;
const char FW_VERSION[] = "1.2.0";

// ETag of the last 200 response; sent back as If-None-Match.
String etag;
unsigned long lastFetch = 0;

//---------------------------------

ImageButton SreenshotButton(
  700,                         // X
  50,                          // Y
  70,                          // touch width
  70,                          // touch height
  "/icons/screenshot2.png"     // shown while saving
);

// pixels underneath the button icon, captured while saving
uint16_t buttonBg[70 * 70];


//----------------------------------------------------
void setup()
{
  Serial.begin(115200);
  delay(1500);

  System.printHeader();
  Serial.print("FW version: ");
  Serial.println(FW_VERSION);

  if (!System.preCheck())
  {
    //return;
  }

  if (!Display.begin())
  {
    return;
  }

  if (!System.postCheck(Display))
  {
    Display.backlight(10);
  }

  Display.clear();

  if (!Display.showPNG("/background.png", 0, 0))
  {
    Display.backlight(100);
  }

  SreenshotButton.draw();

  dy = 22;
  Display.drawText(0 , dy, __DATE__, TFT_GREEN);

  if ( loadConfigSD() == false)  // load configuration: WiFi, frame host, ...
     {
     Display.drawText(400 , dy*2,"no SD-Card - use default",TFT_RED);
     }

  snprintf(szTemp,sizeof(szTemp),"SSID: %s",config.wifiSSID.c_str());
  Display.drawText(0 , dy*2,szTemp,TFT_GREEN);

  if (config.wifiPASS == "DefaultPassword")
     {
     Display.drawText(0 , dy*3,"passwort missing - STOP WORKING !!!",TFT_RED);
     delay(5000);
     while(1);
     }

  snprintf(szTemp,sizeof(szTemp),"Frame: %s:%d",config.frameHost.c_str(),config.framePort);
  Display.drawText(0 , dy*4,szTemp,TFT_GREEN);

  if (setup_wifi() == WL_CONNECTED)
     Display.drawText(0 , dy*5,"wifi connected",TFT_GREEN);
  else
     Display.drawText(0 , dy*5,"no wifi",TFT_RED);

  lastFetch = millis();
  fetchCollage();

  delay(2000);
  Display.backlight(100);
}
//----------------------------------------------------------
int setup_wifi() {

  delay(10);
  // We start by connecting to a WiFi network
  Serial.println();
  Serial.print("Connecting to ");
  Serial.println(config.wifiSSID.c_str());
  Serial.flush();

  WiFi.begin(
  config.wifiSSID.c_str(),
  config.wifiPASS.c_str()
   );

  int i;
  i=0;
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    i++;
    Serial.print(".");
    if ( i> 20) break;    // timeout after 10 s
  }

  if (WiFi.status() == WL_CONNECTED)
     {
     Serial.println("");
     Serial.println("WiFi connected");
     Serial.println("IP address: ");
     Serial.println(WiFi.localIP());
     Serial.flush();

     snprintf(szTemp,sizeof(szTemp),"IP: %s",WiFi.localIP().toString().c_str());
     Display.drawText(0 , dy*6,szTemp,TFT_GREEN);

     // read MAC address
     mac = WiFi.macAddress();
     Serial.print("MAC: ");
     Serial.println(mac);
     }

  Serial.flush();

  return(WiFi.status());
}

//-----------------------------------------------------------------------
// Get /collage.png from fugleramme. At 304 the last image keeps on the screen.

bool fetchCollage()
{
  HTTPClient http;
  static const char* headerKeys[] = {"ETag"};
  http.collectHeaders(headerKeys, 1);

  String url = String("http://") + config.frameHost
             + ":" + config.framePort + "/collage.png";

  if (!http.begin(url))
  {
    Serial.println("[FRAME] begin failed (dns/connect?)");
    http.end();
    return false;
  }

  if (etag.length())
    http.addHeader("If-None-Match", etag);

  int code = http.GET();

  if (code == 304)
  {
    Serial.println("[FRAME] 304 - not modified");
    http.end();
    return true;
  }

  if (code != 200)
  {
    Serial.printf("[FRAME] GET code=%d\n", code);
    http.end();
    return false;
  }

  etag = http.header("ETag");

  File file = SD.open("/collage.png", FILE_WRITE);
  if (!file)
  {
    Serial.println("[FRAME] cannot open /collage.png");
    http.end();
    return false;
  }

  NetworkClient* in = http.getStreamPtr();
  uint8_t buf[2048];
  long remaining = http.getSize();
  long total = 0;

  while (remaining > 0)
  {
    while (!in->available() && remaining > 0)
      delay(1);

    int n = in->read(buf, (remaining < (long)sizeof(buf)) ? remaining : (long)sizeof(buf));
    if (n <= 0)
      break;

    file.write(buf, n);
    total += n;
    remaining -= n;
  }

  file.close();
  http.end();

  Serial.printf("[FRAME] saved: %ld bytes, etag '%s'\n", total, etag.c_str());

  if (!Display.showPNG("/collage.png", 0, -10))
  {
    Serial.println("[FRAME] could not display PNG");
    return false;
  }

  return true;
}

//-------------------------------------------------------------------

// Copy the current /collage.png to /collage_NNNN.png. The number is the
// highest one already on the SD card + 1, so it survives a restart;
// after 9999 it wraps to 1 and overwrites. Keeps at most
// MAX_SAVED_COLLAGES pictures; warns briefly when the oldest one is
// removed.
void saveNumberedCollage()
{
  int maxNum = 0, minNum = 1000000, count = 0;
  char oldestName[32] = "";

  File dir = SD.open("/");
  File entry;
  while ((entry = dir.openNextFile()))
  {
    if (!entry.isDirectory())
    {
      // match the base name, with or without a leading path
      const char *base = strrchr(entry.name(), '/');
      base = base ? base + 1 : entry.name();
      int num;
      if (sscanf(base, "collage_%d.png", &num) == 1)
      {
        count++;
        if (num > maxNum) maxNum = num;
        if (num < minNum)
        {
          minNum = num;
          snprintf(oldestName, sizeof(oldestName), "/%s", base);
        }
      }
    }
    entry.close();
  }
  dir.close();

  char name[32];
  int next = (maxNum >= 9999) ? 1 : maxNum + 1;
  snprintf(name, sizeof(name), "/collage_%04d.png", next);

  File src = SD.open("/collage.png", FILE_READ);
  File dst = SD.open(name, FILE_WRITE);
  if (!src || !dst)
  {
    if (src) src.close();
    if (dst) dst.close();
    return;
  }
  uint8_t buf[512];
  while (src.available())
  {
    int n = src.read(buf, (src.available() < (long)sizeof(buf)) ? (int)src.available() : (int)sizeof(buf));
    if (n <= 0) break;
    dst.write(buf, n);
  }
  src.close();
  dst.close();
  Serial.printf("[SAVE] saved %s\n", name);

  if (count >= MAX_SAVED_COLLAGES)
  {
    SD.remove(oldestName);
    char warn[64];
    snprintf(warn, sizeof(warn), "removed %s (max %d)", oldestName, MAX_SAVED_COLLAGES);
    Serial.printf("[SAVE] %s\n", warn);
    Display.drawText(0, dy*7, warn, TFT_RED);
    delay(2000);
    Display.showPNG("/collage.png", 0, -10);
  }
}

//-------------------------------------------------------------------

void loop()
{
#if DISPLAY_USE_TOUCH
  uint16_t x = 0;
  uint16_t y = 0;

  if (Display.wasPressed(x, y))
  {
    if (SreenshotButton.contains(x, y))
    {
      // show the pressed icon, save, then put the picture back
      Display.readPixels(700, 50, 70, 70, buttonBg);
      SreenshotButton.draw();
      saveNumberedCollage();
      Display.drawPixels(700, 50, 70, 70, buttonBg);
    }
  }
#endif

  if (millis() - lastFetch >= FETCH_INTERVAL_MS)
  {
    lastFetch = millis();
    fetchCollage();
  }

  delay(10);
}