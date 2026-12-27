#pragma once

#include "ProvisionFrame.h"

// Keep network credentials in their dedicated preferences namespace and wipe
// the transient frame after every save attempt.
class ProvisionStore {
public:
  static const char* key(ProvisionFrame::Kind kind) {
    switch (kind) {
      case ProvisionFrame::Kind::SSID:
        return "ssid";
      case ProvisionFrame::Kind::PASSWORD:
        return "password";
    }
    return nullptr;
  }

  template <typename Preferences> static bool save(Preferences& prefs, ProvisionFrame& frame) {
    const char* name = key(frame.kind());
    bool ok = false;
    if (frame.complete() && name && prefs.begin("chamber-net", false)) {
      ok = prefs.putBytes(name, frame.data(), frame.size()) == frame.size();
      prefs.end();
    }
    frame.clear();
    return ok;
  }

  template <typename Preferences> static bool erase(Preferences& prefs) {
    if (!prefs.begin("chamber-net", false)) {
      return false;
    }
    const bool ok = prefs.clear();
    prefs.end();
    return ok;
  }
};
