#pragma once

namespace PowerSourceGate {
// Missing PSU sensing or a mux reporting USB selection both mean USB-only
// operation, so an open/failed sense path cannot authorize normal-power behavior.
inline bool usbOnly(bool psuPresent, bool muxSelectsUsb) {
  return !psuPresent || muxSelectsUsb;
}
}
