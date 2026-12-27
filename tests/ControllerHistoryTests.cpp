#include "../firmware/ChamberHeater/ControllerHistory.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>

int main() {
  ControllerHistory history;
  assert(history.snapshot().count == 0);

  history.add(21.25f, 45.0f, 0.0f, 0, 10);
  history.add(NAN, 46.0f, 0.5f, 2, 20);
  ControllerHistorySnapshot snapshot = history.snapshot();
  assert(snapshot.count == 2);
  assert(snapshot.points[0].uptimeSeconds == 10);
  assert(snapshot.points[0].temperatureTenthsC == 213);
  assert(snapshot.points[0].outputPercent == 0);
  assert(snapshot.points[1].uptimeSeconds == 20);
  assert(snapshot.points[1].temperatureTenthsC == INT16_MIN);
  assert(snapshot.points[1].outputPercent == 50);
  assert(snapshot.points[1].fault == 2);

  for (uint32_t i = 3; i <= 15; ++i) {
    history.add(static_cast<float>(i), 45.0f, i == 3 ? -0.1f : 1.1f, 0, i * 10);
  }
  snapshot = history.snapshot();
  assert(snapshot.count == ControllerHistory::kCapacity);
  assert(snapshot.points[0].uptimeSeconds == 40);
  assert(snapshot.points[11].uptimeSeconds == 150);
  assert(snapshot.points[0].outputPercent == 100);
  assert(snapshot.points[11].outputPercent == 100);
}
