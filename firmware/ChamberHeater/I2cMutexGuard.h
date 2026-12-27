#pragma once

#include <Arduino.h>
#include <freertos/semphr.h>

// The display, touch, codec and board expander share I2C. A scoped lock keeps
// their transactions serialized and releases the bus on every early return.
class I2cMutexGuard {
public:
  explicit I2cMutexGuard(SemaphoreHandle_t mutex, TickType_t timeout = portMAX_DELAY): mutex_(mutex), locked_(mutex_ && xSemaphoreTake(mutex_, timeout) == pdTRUE) {
  }

  ~I2cMutexGuard() {
    if (locked_) {
      xSemaphoreGive(mutex_);
    }
  }

  bool locked() const {
    return locked_;
  }

  I2cMutexGuard(const I2cMutexGuard&) = delete;
  I2cMutexGuard& operator=(const I2cMutexGuard&) = delete;

private:
  SemaphoreHandle_t mutex_;
  bool locked_;
};
