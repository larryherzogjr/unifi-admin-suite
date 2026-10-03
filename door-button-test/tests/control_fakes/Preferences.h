#pragma once
#include <string>
struct Preferences {
  std::string pending;
  bool beginOk = true, writeOk = true, removeOk = true;
  bool begin(const char *, bool) { return beginOk; }
  bool isKey(const char *) { return !pending.empty(); }
  size_t putString(const char *, const char *value) {
    if (!writeOk) return 0;
    pending = value;
    return pending.length();
  }
  std::string getString(const char *) { return pending; }
  bool remove(const char *) {
    if (!removeOk) return false;
    pending.clear();
    return true;
  }
};
