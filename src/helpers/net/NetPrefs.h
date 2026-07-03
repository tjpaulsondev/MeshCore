#pragma once
#include <stdint.h>
#include <stddef.h>

struct NetPrefs {
  uint8_t  wifi_enabled;
  char     wifi_ssid[33];
  char     wifi_pwd[64];
  char     api_token[65];
  char     ingest_url[128];
  char     ingest_token[65];
  uint16_t push_interval_secs;

  void setDefaults();
};

size_t netPrefsSerialize(uint8_t* out, size_t cap, const NetPrefs& p);
bool   netPrefsDeserialize(NetPrefs& out, const uint8_t* in, size_t len);
