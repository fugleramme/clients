#pragma once

#include <Arduino.h>

struct AppConfig {
  String wifiSSID   = "DefaultWLAN";
  String wifiPASS   = "DefaultPassword";

  String frameHost  = "bird-watcher";
  uint16_t framePort = 8080;
};

extern AppConfig config;

bool loadConfigSD();
