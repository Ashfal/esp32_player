#include "level_meter.h"
#include <math.h>

static volatile float v_level = 0.0f;
static volatile float v_peak = 0.0f;
static uint32_t counter = 0;
static float sumSq = 0.0f;
static float blockPeak = 0.0f;

// Update from audio task. Compute short RMS every 256 samples to reduce jitter.
// Uses volatile floats for simple cross-task visibility (single writer, single reader).
void LevelMeter::reset() {
  noInterrupts();
  v_level = 0.0f;
  v_peak = 0.0f;
  interrupts();
  counter = 0;
  sumSq = 0.0f;
  blockPeak = 0.0f;
}

void LevelMeter::update(int16_t left, int16_t right) {
  float l = (float)left / 32768.0f;
  float r = (float)right / 32768.0f;
  float m = (fabsf(l) + fabsf(r)) * 0.5f;
  sumSq += m * m;
  if (m > blockPeak) blockPeak = m;

  counter++;
  if (counter >= 256) {
    float rms = sqrtf(sumSq / (float)counter);
    // Scale and compress for visual response
    float lin = rms * 3.0f;
    if (lin > 1.0f) lin = 1.0f;
    float db = 20.0f * log10f(lin > 0.0001f ? lin : 0.0001f);
    float normalized = constrain((db + 40.0f) / 40.0f, 0.0f, 1.0f); // -40dB..0dB -> 0..1

    float cur = v_level;
    float smoothed = cur * 0.70f + normalized * 0.30f;
    if (normalized > cur) smoothed = normalized; // fast attack

    float pk = v_peak;
    float p = blockPeak;
    if (p > pk) pk = p;        // fast attack
    else pk *= 0.985f;         // slow decay
    if (pk < smoothed) pk = smoothed;

    noInterrupts();
    v_level = smoothed;
    v_peak = pk;
    interrupts();

    counter = 0;
    sumSq = 0.0f;
    blockPeak = 0.0f;
  }
}

void LevelMeter::set(float level, float peak) {
  noInterrupts();
  v_level = constrain(level, 0.0f, 1.0f);
  v_peak  = constrain(peak, 0.0f, 1.0f);
  interrupts();
}

float LevelMeter::level() { noInterrupts(); float v = v_level; interrupts(); return v; }
float LevelMeter::peak()  { noInterrupts(); float v = v_peak;  interrupts(); return v; }
