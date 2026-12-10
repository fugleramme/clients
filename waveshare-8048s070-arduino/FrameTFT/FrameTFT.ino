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

// ETag of the last 200 response; sent back as If-None-Match.
String etag;
unsigned long lastFetch = 0;

//---------------------------------

ImageButton SreenshotButton(
  700,                         // X
  50,                          // Y
  70,                          // touch width
  70,                          // touch height
  "/icons/screenshot.png",
  "/icons/screenshot2.png",
  false                        // initial state OFF
);


//----------------------------------------------------
void setup()
{
  Serial.begin(115200);
  delay(1500);

  System.printHeader();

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

void loop()
{
#if DISPLAY_USE_TOUCH
  uint16_t x = 0;
  uint16_t y = 0;

  if (Display.wasPressed(x, y))
  {
    if (SreenshotButton.handleTouch(x, y))
    {
      Display.showPNGAlpha("/icons/screenshot2.png", 700, 50);
      Display.saveScreenshotToSD("/screenshot.bmp");
      Display.showPNGAlpha("/icons/screenshot.png", 700, 50);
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