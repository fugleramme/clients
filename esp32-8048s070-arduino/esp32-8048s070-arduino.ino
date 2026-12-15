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
const char FW_VERSION[] = "1.4.2";

// Abort the collage body download when no bytes arrive for this long: a
// half-open connection (no FIN, no RST) would otherwise block loop() forever.
// 20 s: the board->Pi link is slow and bursty (~48 KB/s, gaps of several
// seconds); 10 s aborted alive transfers. Kept below the 30 s fetch
// interval so one dying attempt cannot block loop() for a whole cycle.
const unsigned long DOWNLOAD_STALL_MS = 20000;

// ETag of the last 200 response; sent back as If-None-Match.
String etag;
unsigned long lastFetch = 0;

//---------------------------------

ImageButton ScreenshotButton(
  700,                         // X
  50,                          // Y
  70,                          // touch width
  70,                          // touch height
  "/icons/screenshot2.png",    // shown while saving
  7                            // touch margin: hit rect ~20% bigger than
                               // the 70x70 button, 7 px per side
);

// pixels underneath the button icon, captured while saving
uint16_t buttonBg[70 * 70];

// last seen WiFi.status(), for the [WIFI] transition log in loop()
int lastWifiStatus = -1;

const char* wifiStatusName(wl_status_t s)
{
  switch (s)
  {
    case WL_IDLE_STATUS:     return "idle";
    case WL_NO_SSID_AVAIL:   return "no ssid available";
    case WL_SCAN_COMPLETED:  return "scan completed";
    case WL_CONNECTED:       return "connected";
    case WL_CONNECT_FAILED:  return "connect failed";
    case WL_CONNECTION_LOST: return "connection lost";
    case WL_DISCONNECTED:    return "disconnected";
  }
  return "unknown";
}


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
    Serial.println("[ERROR] pre-check failed - halting");
    while (1) delay(1000);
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

  ScreenshotButton.draw();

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
     Display.backlight(100);   // the halt message must be readable
     Display.drawText(0 , dy*3,"password missing - STOP WORKING !!!",TFT_RED);
     delay(5000);
     while(1);
     }

  snprintf(szTemp,sizeof(szTemp),"Frame: %s:%d",config.frameHost.c_str(),config.framePort);
  Display.drawText(0 , dy*4,szTemp,TFT_GREEN);

  if (setup_wifi() == WL_CONNECTED)
     Display.drawText(0 , dy*5,"wifi connected",TFT_GREEN);
  else
     Display.drawText(0 , dy*5,"no wifi",TFT_RED);

  lastWifiStatus = WiFi.status();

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

  // Logged before the request: a hang then shows up as "stuck after GET".
  Serial.printf("[FRAME] GET %s (have etag '%s')\n", url.c_str(), etag.c_str());

  http.setConnectTimeout(10000);
  http.setTimeout(10000);   // TCP read timeout: a stalled socket cannot block

  if (!http.begin(url))
  {
    Serial.println("[FRAME] begin failed (dns/connect?)");
    http.end();
    return false;
  }

  if (etag.length())
    http.addHeader("If-None-Match", etag);

  int code = http.GET();
  Serial.printf("[FRAME] code=%d\n", code);

  if (code == 304)
  {
    Serial.println("[FRAME] 304 - not modified");
    http.end();
    return true;
  }

  if (code != 200)
  {
    http.end();
    return false;
  }

  String newEtag = http.header("ETag");
  long expected = http.getSize();

  // Download into a temp file and rename only after a complete transfer,
  // so a failed download never truncates the /collage.png the screenshot
  // button copies.
  File file = SD.open("/collage.tmp.png", FILE_WRITE);
  if (!file)
  {
    Serial.println("[FRAME] cannot open /collage.tmp.png");
    http.end();
    return false;
  }

  NetworkClient* in = http.getStreamPtr();
  uint8_t buf[2048];
  long remaining = expected;
  long total = 0;
  unsigned long lastByte = millis();
  bool ok = true;

  while (remaining > 0)
  {
    while (!in->available() && remaining > 0)
    {
      if (millis() - lastByte > DOWNLOAD_STALL_MS)
      {
        Serial.println("[FRAME] download stalled - aborting");
        ok = false;
        break;
      }
      delay(1);
    }
    if (!ok)
      break;

    int n = in->read(buf, (remaining < (long)sizeof(buf)) ? remaining : (long)sizeof(buf));
    if (n <= 0)
    {
      Serial.println("[FRAME] download interrupted (read <= 0)");
      ok = false;
      break;
    }

    file.write(buf, n);
    total += n;
    remaining -= n;
    lastByte = millis();
  }

  file.close();
  http.end();

  // The ETag is committed only after a complete download AND a successful
  // draw. Committing it with the response headers used to leave the new
  // ETag in RAM while the screen kept the old picture when the transfer or
  // the draw failed: every later fetch then answered 304 and the display
  // stayed stale until a restart cleared the RAM-only ETag.
  if (!ok || (expected > 0 && total != expected))
  {
    Serial.printf("[FRAME] download incomplete (%ld of %ld bytes) - keeping etag '%s'\n",
                  total, expected, etag.c_str());
    SD.remove("/collage.tmp.png");
    return false;
  }

  // Atomic swap: the new picture only replaces /collage.png once whole.
  SD.remove("/collage.png");
  if (!SD.rename("/collage.tmp.png", "/collage.png"))
  {
    Serial.println("[FRAME] rename /collage.tmp.png failed - keeping etag");
    SD.remove("/collage.tmp.png");
    return false;
  }

  Serial.printf("[FRAME] saved: %ld bytes, etag '%s'\n", total, newEtag.c_str());

  if (!Display.showPNG("/collage.png", 0, -10))
  {
    Serial.println("[FRAME] could not display PNG - keeping old etag");
    return false;
  }

  etag = newEtag;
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
  int ws = WiFi.status();
  if (ws != lastWifiStatus)
  {
    Serial.printf("[WIFI] %s -> %s\n",
                  wifiStatusName((wl_status_t)lastWifiStatus),
                  wifiStatusName((wl_status_t)ws));
    lastWifiStatus = ws;
  }

#if DISPLAY_USE_TOUCH
  uint16_t x = 0;
  uint16_t y = 0;

  if (Display.wasPressed(x, y))
  {
    // The button occupies the SAME physical pixels on the panel in both
    // orientations (owner's choice): rotation 1 maps logical (x,y) ->
    // physical (799-y, x), so the widescreen rect (700, 50) 70x70 lands
    // on logical (50, 29) in portrait - visually top-left of the turned
    // page. The hit rect is larger than this (touch margin, see ctor).
    int bx = (Display.rotation() == 0) ? 700 : 50;
    int by = (Display.rotation() == 0) ? 50  : 29;
    ScreenshotButton.setPos(bx, by);

    if (ScreenshotButton.contains(x, y))
    {
      // show the pressed icon, save, then put the picture back
      Display.readPixels(bx, by, 70, 70, buttonBg);
      ScreenshotButton.draw();
      saveNumberedCollage();
      Display.drawPixels(bx, by, 70, 70, buttonBg);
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
