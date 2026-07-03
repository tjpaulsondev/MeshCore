#pragma once
#include <stddef.h>

namespace netcfg {
  bool validSsid(const char* s);
  bool validWifiPassword(const char* s);
  bool validToken(const char* s);
  bool validIngestUrl(const char* s);
  bool validPushInterval(long secs);
}
