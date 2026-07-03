#pragma once
#ifdef WITH_WIFI
#include <helpers/net/NetPrefs.h>

class WiFiManager {
  bool _needs_reconnect = false;
  bool _started = false;
  unsigned long _last_attempt = 0;
  char _ip[16] = "0.0.0.0";
public:
  void begin(const NetPrefs& prefs);
  void loop();
  bool isConnected() const;
  const char* ip();
};
#endif
