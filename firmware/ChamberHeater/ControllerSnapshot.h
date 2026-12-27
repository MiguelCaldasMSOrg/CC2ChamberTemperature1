#pragma once

#include <stdint.h>

struct ControllerSnapshot {
  float temperature;
  float setpoint;
  float output;
  uint64_t uptimeMs;
  uint8_t load;
  uint8_t enabled;
  uint8_t fault;
  uint8_t state;
  uint8_t sensorReady;
  uint8_t usbOnlyPower;
  uint8_t sdReady;
  uint8_t pairingOpen;
  uint8_t showPasskey;
  uint8_t settingsDirty;
  uint32_t passkey;
  float kp;
  float ki;
  char utc[21];
};

// UI, HTTP and radio workers consume one coherent copy instead of reading
// controller globals independently while loop() updates them.
class ControllerSnapshotStore {
public:
  void publish(const ControllerSnapshot& snapshot) {
    portENTER_CRITICAL(&lock_);
    value_ = snapshot;
    portEXIT_CRITICAL(&lock_);
  }

  ControllerSnapshot read() {
    ControllerSnapshot result;
    portENTER_CRITICAL(&lock_);
    result = value_;
    portEXIT_CRITICAL(&lock_);
    return result;
  }

private:
  portMUX_TYPE lock_ = portMUX_INITIALIZER_UNLOCKED;
  ControllerSnapshot value_ = {};
};
