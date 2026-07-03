#pragma once
#ifdef WITH_WIFI
#include "NetPrefs.h"
#include <helpers/CommonCLI.h>   // for the project-wide FILESYSTEM typedef
namespace netstore {
  bool load(FILESYSTEM* fs, NetPrefs& out);
  bool save(FILESYSTEM* fs, const NetPrefs& p);
}
#endif
