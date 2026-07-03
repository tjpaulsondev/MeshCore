#include "NetPrefs.h"
#include "NetConfigValidate.h"
#include <string.h>

static const uint32_t NETPREFS_MAGIC = 0x4E455450; // 'NETP'
static const uint8_t  NETPREFS_VER   = 1;

// Fixed on-disk layout: magic(4) ver(1) wifi_enabled(1) push(2) + 5 fixed char arrays.
static const size_t BODY =
    1 /*wifi_enabled*/ + 2 /*push*/ +
    sizeof(((NetPrefs*)0)->wifi_ssid) + sizeof(((NetPrefs*)0)->wifi_pwd) +
    sizeof(((NetPrefs*)0)->api_token) + sizeof(((NetPrefs*)0)->ingest_url) +
    sizeof(((NetPrefs*)0)->ingest_token);
static const size_t TOTAL = 5 + BODY;

void NetPrefs::setDefaults() {
  wifi_enabled = 0;
  wifi_ssid[0] = 0;
  wifi_pwd[0] = 0;
  api_token[0] = 0;
  ingest_url[0] = 0;
  ingest_token[0] = 0;
  push_interval_secs = 60;
}

size_t netPrefsSerialize(uint8_t* out, size_t cap, const NetPrefs& p) {
  if (cap < TOTAL) return 0;
  uint8_t* w = out;
  memcpy(w, &NETPREFS_MAGIC, 4); w += 4;
  *w++ = NETPREFS_VER;
  *w++ = p.wifi_enabled ? 1 : 0;
  memcpy(w, &p.push_interval_secs, 2); w += 2;
  memcpy(w, p.wifi_ssid, sizeof(p.wifi_ssid)); w += sizeof(p.wifi_ssid);
  memcpy(w, p.wifi_pwd, sizeof(p.wifi_pwd)); w += sizeof(p.wifi_pwd);
  memcpy(w, p.api_token, sizeof(p.api_token)); w += sizeof(p.api_token);
  memcpy(w, p.ingest_url, sizeof(p.ingest_url)); w += sizeof(p.ingest_url);
  memcpy(w, p.ingest_token, sizeof(p.ingest_token)); w += sizeof(p.ingest_token);
  return (size_t)(w - out);
}

// Copy a fixed field ensuring null-termination, then default it if it fails its validator.
template <size_t N>
static void loadField(char (&dst)[N], const uint8_t*& r, bool (*ok)(const char*)) {
  memcpy(dst, r, N); r += N;
  dst[N - 1] = 0;                    // force termination
  if (!ok(dst)) dst[0] = 0;          // invalid -> empty default
}

bool netPrefsDeserialize(NetPrefs& out, const uint8_t* in, size_t len) {
  out.setDefaults();
  if (len < TOTAL) return false;
  uint32_t magic; memcpy(&magic, in, 4);
  if (magic != NETPREFS_MAGIC) return false;
  if (in[4] != NETPREFS_VER) return false;
  const uint8_t* r = in + 5;
  out.wifi_enabled = (*r++) ? 1 : 0;
  memcpy(&out.push_interval_secs, r, 2); r += 2;
  if (!netcfg::validPushInterval(out.push_interval_secs)) out.push_interval_secs = 60;
  loadField(out.wifi_ssid, r, netcfg::validSsid);
  loadField(out.wifi_pwd, r, netcfg::validWifiPassword);
  loadField(out.api_token, r, netcfg::validToken);
  loadField(out.ingest_url, r, netcfg::validIngestUrl);
  loadField(out.ingest_token, r, netcfg::validToken);
  return true;
}
