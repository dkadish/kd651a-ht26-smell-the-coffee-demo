#include "../src/breath_detector.h"
#include <cassert>

int main() {
  const BreathSettings settings = {0.9f, 0.4f, 1000, 2000, 10000, 30000};
  BreathDetector detector(settings);

  assert(!detector.sample(31.1f, 1000));
  assert(detector.sample(31.7f, 1500));
  assert(detector.state() == BreathState::Active);
  assert(!detector.sample(32.7f, 2000));  // same rising pulse
  assert(!detector.sample(32.8f, 2500));
  assert(!detector.sample(32.9f, 3000));
  assert(!detector.sample(33.0f, 3500));
  assert(detector.sample(33.7f, 4000));  // a new pulse

  detector.update(13999);
  assert(detector.state() == BreathState::Active);
  detector.update(14000);
  assert(detector.state() == BreathState::After);
  assert(!detector.sample(33.0f, 14500));  // stale comparison is discarded
  assert(detector.sample(33.7f, 15000));
  assert(detector.state() == BreathState::Active);

  detector.update(25000);
  assert(detector.state() == BreathState::After);
  detector.update(54999);
  assert(detector.state() == BreathState::After);
  detector.update(55000);
  assert(detector.state() == BreathState::Background);

  BreathDetector wrapping(settings);
  assert(!wrapping.sample(30.0f, UINT32_MAX - 1000));
  assert(wrapping.sample(30.6f, UINT32_MAX - 500));
  wrapping.update(9500);
  assert(wrapping.state() == BreathState::After);

  const float observed[] = {
    31.12f, 31.26f, 31.86f, 32.86f, 33.66f, 34.68f, 35.22f, 35.38f,
    35.49f, 35.48f, 36.17f, 37.10f, 37.26f, 37.28f, 37.12f, 37.04f,
    36.87f, 36.80f, 36.67f, 36.74f, 37.99f, 38.70f, 38.66f, 38.45f,
    38.51f, 38.58f, 38.59f, 38.56f, 38.33f, 38.79f, 39.65f, 40.58f
  };
  BreathDetector trace(settings);
  unsigned events = 0;
  for (unsigned i = 0; i < sizeof(observed) / sizeof(observed[0]); ++i) {
    if (trace.sample(observed[i], i * 500)) ++events;
  }
  assert(events == 4);
}
