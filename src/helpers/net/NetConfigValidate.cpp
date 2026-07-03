#include "NetConfigValidate.h"
#include <string.h>

namespace netcfg {

static bool isCtrl(unsigned char c) { return c < 0x20 || c == 0x7F; }

bool validSsid(const char* s) {
  if (!s) return false;
  size_t n = strnlen(s, 33);
  if (n < 1 || n > 32) return false;
  for (size_t i = 0; i < n; i++) if (isCtrl((unsigned char)s[i])) return false;
  return true;
}

bool validWifiPassword(const char* s) {
  if (!s) return false;
  size_t n = strnlen(s, 64);
  if (n == 0) return true;                 // open network
  if (n < 8 || n > 63) return false;
  for (size_t i = 0; i < n; i++) if (isCtrl((unsigned char)s[i])) return false;
  return true;
}

bool validToken(const char* s) {
  if (!s) return false;
  size_t n = strnlen(s, 65);
  if (n < 16 || n > 64) return false;
  for (size_t i = 0; i < n; i++) {
    unsigned char c = (unsigned char)s[i];
    if (c <= 0x20 || c >= 0x7F) return false;  // printable, no space
  }
  return true;
}

bool validIngestUrl(const char* s) {
  if (!s) return false;
  size_t len = strnlen(s, 128);
  if (len == 0 || len > 127) return false;
  size_t off;
  if (strncmp(s, "https://", 8) == 0) off = 8;
  else if (strncmp(s, "http://", 7) == 0) off = 7;
  else return false;
  const char* q = s + off;
  size_t hostlen = 0;
  while (*q && *q != ':' && *q != '/') {
    char c = *q;
    bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '-';
    if (!ok) return false;
    q++; hostlen++;
  }
  if (hostlen == 0) return false;
  if (*q == ':') {
    q++;
    long port = 0; size_t digits = 0;
    while (*q && *q != '/') {
      if (*q < '0' || *q > '9') return false;
      port = port * 10 + (*q - '0'); digits++;
      if (port > 65535) return false;
      q++;
    }
    if (digits == 0 || port < 1) return false;
  }
  if (*q) {
    if (*q != '/') return false;
    while (*q) { if (isCtrl((unsigned char)*q)) return false; q++; }
  }
  return true;
}

bool validPushInterval(long secs) { return secs >= 15 && secs <= 3600; }

}
