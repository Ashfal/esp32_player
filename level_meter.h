#pragma once
#include <Arduino.h>

// Thread-safe VU level source. Updated by audio output (audio task),
// read by UI task.
namespace LevelMeter {
  void reset();
  void update(int16_t left, int16_t right); // call for each PCM sample
  void set(float level, float peak);       // set directly from a library VU event (0..1)
  float level();   // 0..1 smoothed level
  float peak();    // 0..1 peak with slow decay
}
