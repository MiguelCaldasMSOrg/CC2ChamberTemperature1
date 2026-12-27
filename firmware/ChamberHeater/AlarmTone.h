#pragma once

#include <stdint.h>

namespace AlarmTone {
// A 48-frame waveform at 48kHz produces a 1kHz tone; short one-second bursts
// make the fault audible without holding the shared audio path continuously.
constexpr uint32_t kSampleRate = 48000;
constexpr uint32_t kFramesPerCycle = 48;
constexpr uint32_t kBurstMs = 120;
constexpr uint32_t kPeriodMs = 1000;
constexpr int32_t kAmplitude = 4800;

inline int16_t sample(uint32_t frame, bool usbOnly) {
  const uint32_t phase = frame % kFramesPerCycle;
  const uint32_t ramp = phase < 24 ? phase : kFramesPerCycle - phase;
  int32_t value = static_cast<int32_t>((ramp * (2 * kAmplitude)) / 24) - kAmplitude;
  if (usbOnly) {
    value /= 2;
  }
  return static_cast<int16_t>(value);
}

inline bool sounding(bool alarm, uint32_t startedAt, uint32_t now) {
  if (!alarm) {
    return false;
  }
  return (now - startedAt) % kPeriodMs < kBurstMs;
}

inline uint32_t untilNextBurst(uint32_t startedAt, uint32_t now) {
  const uint32_t phase = (now - startedAt) % kPeriodMs;
  return phase < kBurstMs ? 0 : kPeriodMs - phase;
}
}
