#ifdef WITH_WIFI
#include "WiFiManager.h"
#include <WiFi.h>
#include <string.h>
#include <helpers/net/NetConfigValidate.h>

void WiFiManager::begin(const NetPrefs& prefs) {
  if (!prefs.wifi_enabled || !netcfg::validSsid(prefs.wifi_ssid)) return;
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.onEvent([this](WiFiEvent_t event, WiFiEventInfo_t info) {
    if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) _needs_reconnect = true;
    else if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) _needs_reconnect = false;
  });
  WiFi.begin(prefs.wifi_ssid, prefs.wifi_pwd[0] ? prefs.wifi_pwd : nullptr);
  _started = true;
}

void WiFiManager::loop() {
  if (!_started) return;
  if (_needs_reconnect && (millis() - _last_attempt > 10000)) {
    WiFi.disconnect();
    WiFi.reconnect();
    _last_attempt = millis();
  }
}

bool WiFiManager::isConnected() const { return WiFi.status() == WL_CONNECTED; }

const char* WiFiManager::ip() {
  strncpy(_ip, WiFi.localIP().toString().c_str(), sizeof(_ip) - 1);
  _ip[sizeof(_ip) - 1] = 0;
  return _ip;
}
#endif
