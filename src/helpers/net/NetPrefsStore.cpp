#ifdef WITH_WIFI
#include "NetPrefsStore.h"

namespace netstore {

static const char* PATH = "/net_prefs";

bool load(FILESYSTEM* fs, NetPrefs& out) {
  out.setDefaults();
  if (!fs->exists(PATH)) return false;
#if defined(RP2040_PLATFORM)
  File f = fs->open(PATH, "r");
#else
  File f = fs->open(PATH);
#endif
  if (!f) return false;
  uint8_t buf[512];
  size_t n = f.read(buf, sizeof(buf));
  f.close();
  return netPrefsDeserialize(out, buf, n);
}

bool save(FILESYSTEM* fs, const NetPrefs& p) {
  uint8_t buf[512];
  size_t n = netPrefsSerialize(buf, sizeof(buf), p);
  if (n == 0) return false;
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  fs->remove(PATH);
  File f = fs->open(PATH, FILE_O_WRITE);
#elif defined(RP2040_PLATFORM)
  File f = fs->open(PATH, "w");
#else
  File f = fs->open(PATH, "w", true);
#endif
  if (!f) return false;
  f.write(buf, n);
  f.close();
  return true;
}

}
#endif
