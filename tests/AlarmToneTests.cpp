#include "../firmware/ChamberHeater/AlarmTone.h"

#include <assert.h>
#include <stdint.h>

int main() {
  for (uint32_t frame = 0; frame < AlarmTone::kFramesPerCycle; ++frame) {
    assert(AlarmTone::sample(frame, false) == AlarmTone::sample(frame + AlarmTone::kFramesPerCycle, false));
    assert(AlarmTone::sample(frame, true) == AlarmTone::sample(frame, false) / 2);
  }
  assert(AlarmTone::sample(24, false) == AlarmTone::kAmplitude);
  assert(AlarmTone::sample(0, false) == -AlarmTone::kAmplitude);
  assert(!AlarmTone::sounding(false, 0, 0));
  assert(AlarmTone::sounding(true, 100, 100));
  assert(AlarmTone::sounding(true, 100, 219));
  assert(!AlarmTone::sounding(true, 100, 220));
  assert(AlarmTone::untilNextBurst(100, 220) == 880);
  const uint32_t start = UINT32_MAX - 50;
  assert(AlarmTone::sounding(true, start, 49));
}
