#include "SystemTools.h"
#include "esp_heap_caps.h"
SystemTools System;
void SystemTools::printHeader() const
{
  Serial.println(); Serial.println("================================");
  Serial.println(" ESP32-8048S070 Base V1.5");
  Serial.println("================================");
}
void SystemTools::printResult(const char*n,bool ok,const char*a,const char*b) const
{ Serial.printf("%-18s : %s\n",n,ok?a:b); }
bool SystemTools::preCheck() const
{
  Serial.println("\n================================\n Pre-check\n================================");
  bool ps=psramFound()&&ESP.getPsramSize()>0;
  if(!ps){ Serial.println("PSRAM missing. Tools -> PSRAM -> OPI PSRAM"); }
  printResult("PSRAM",ps);
  constexpr size_t req=((1152*4+1)*2);
  bool pb=PNG_MAX_BUFFERED_PIXELS>=req;
  if(!pb){ Serial.println("build with -DPNG_MAX_BUFFERED_PIXELS=9218 (compiler.cpp.extra_flags):"); Serial.printf("see README.md / HACKING.md, need at least %u\n",(unsigned)req); }
  printResult("PNGdec Buffer",pb);
  return ps&&pb;
}
bool SystemTools::postCheck(DisplayManager &d)
{
  Serial.println("\n================================\n Hardware check\n================================");
  bool ok=true;
  bool disp=d.width()==800&&d.height()==480; printResult("Display",disp); ok&=disp;
  bool sd=d.initSD(); printResult("SD card",sd); ok&=sd;
#if DISPLAY_USE_TOUCH
  bool touch=d.initTouch(); printResult("GT911 Touch",touch); ok&=touch;
#else
  printResult("Touch",true,"disabled","");
#endif
  printMemory(); return ok;
}
void SystemTools::printMemory() const
{
  Serial.println("\nMemory:");
  Serial.printf("  PSRAM total : %u bytes\n",ESP.getPsramSize());
  Serial.printf("  PSRAM free  : %u bytes\n",ESP.getFreePsram());
  Serial.printf("  Heap free   : %u bytes\n",ESP.getFreeHeap());
  Serial.printf("  DMA free    : %u bytes\n",heap_caps_get_free_size(MALLOC_CAP_DMA));
}
