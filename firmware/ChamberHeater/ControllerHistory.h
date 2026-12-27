#pragma once

#include <math.h>
#include <stdint.h>
#include <limits.h>

struct ControllerHistoryPoint {
  uint32_t uptimeSeconds = 0;
  int16_t temperatureTenthsC = INT16_MIN;
  int16_t setpointTenthsC = 0;
  uint8_t outputPercent = 0;
  uint8_t fault = 0;
};

struct ControllerHistorySnapshot {
  static constexpr uint8_t kCapacity = 12;
  uint8_t count = 0;
  ControllerHistoryPoint points[kCapacity] = {};
};

// Keep a small, volatile sample ring for the display; chronological snapshots
// decouple UI rendering from the controller's live state and SD write latency.
class ControllerHistory {
public:
  static constexpr uint8_t kCapacity = ControllerHistorySnapshot::kCapacity;

  void add(float temperature, float setpoint, float output, uint8_t fault, uint32_t uptimeSeconds) {
    ControllerHistoryPoint& point = points_[next_];
    point.uptimeSeconds = uptimeSeconds;
    point.temperatureTenthsC = tenths(temperature);
    point.setpointTenthsC = tenths(setpoint);
    point.outputPercent = static_cast<uint8_t>(output <= 0.0f ? 0 : output >= 1.0f ? 100 : output * 100.0f + 0.5f);
    point.fault = fault;
    next_ = static_cast<uint8_t>((next_ + 1) % kCapacity);
    if (count_ < kCapacity) {
      ++count_;
    }
  }

  ControllerHistorySnapshot snapshot() const {
    ControllerHistorySnapshot result;
    result.count = count_;
    const uint8_t first = static_cast<uint8_t>((next_ + kCapacity - count_) % kCapacity);
    for (uint8_t i = 0; i < count_; ++i) {
      result.points[i] = points_[(first + i) % kCapacity];
    }
    return result;
  }

private:
  static int16_t tenths(float value) {
    if (!isfinite(value) || value < -3276.7f || value > 3276.6f) {
      return INT16_MIN;
    }
    return static_cast<int16_t>(value * 10.0f + (value < 0.0f ? -0.5f : 0.5f));
  }

  ControllerHistoryPoint points_[kCapacity] = {};
  uint8_t next_ = 0;
  uint8_t count_ = 0;
};
