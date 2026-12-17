#pragma once
#include <Arduino.h>
#include <AudioOutput.h>
#include <math.h>
#include "level_meter.h"

// Simple 3-band (bass/mid/treble) EQ wrapper around another AudioOutput.
// Bands: low shelf ~120Hz, peaking ~1kHz, high shelf ~8kHz
// Gain range per band: -12..+12 dB
class AudioOutputEQ : public AudioOutput {
public:
  AudioOutputEQ() : _out(nullptr), _sampleRate(44100), _channels(2) {
    setGainsDb(0, 0, 0);
    reset();
  }

  void setOutput(AudioOutput *out) { _out = out; }

  void setGainsDb(int bassDb, int midDb, int trebleDb) {
    _bassDb = constrain(bassDb, -12, 12);
    _midDb  = constrain(midDb, -12, 12);
    _trebDb = constrain(trebleDb, -12, 12);
    recalc();
  }

  int bassDb() const { return _bassDb; }
  int midDb() const { return _midDb; }
  int trebDb() const { return _trebDb; }

  // AudioOutput interface
  virtual bool SetRate(int hz) override {
    _sampleRate = hz > 0 ? hz : 44100;
    recalc();
    if (_out) return _out->SetRate(hz);
    return true;
  }
  virtual bool SetBitsPerSample(int bits) { (void)bits; return true; }
  virtual bool SetChannels(int channels) override { _channels = channels; if (_out) return _out->SetChannels(channels); return true; }
  virtual bool SetGain(float gain) override { if (_out) return _out->SetGain(gain); return true; }
  virtual bool begin() override { reset(); if (_out) return _out->begin(); return true; }
  virtual bool stop() override { if (_out) return _out->stop(); return true; }
  virtual bool ConsumeSample(int16_t sample[2]) override {
    if (!_out) return false;
    int16_t s[2];
    s[0] = process(sample[0], 0);
    s[1] = process(sample[1], _channels > 1 ? 1 : 0);
    LevelMeter::update(s[0], s[1]);
    return _out->ConsumeSample(s);
  }

private:
  struct Biquad {
    float b0=1, b1=0, b2=0, a1=0, a2=0;
    float z1l=0, z2l=0, z1r=0, z2r=0;
    inline float process(float in, int ch) {
      float z1 = (ch==0)?z1l:z1r;
      float z2 = (ch==0)?z2l:z2r;
      float out = in * b0 + z1;
      float nz1 = in * b1 - a1 * out + z2;
      float nz2 = in * b2 - a2 * out;
      if (ch==0) { z1l = nz1; z2l = nz2; } else { z1r = nz1; z2r = nz2; }
      return out;
    }
    void reset() { z1l=z2l=z1r=z2r=0; }
  };

  AudioOutput *_out;
  int _sampleRate;
  int _channels;
  int _bassDb = 0;
  int _midDb = 0;
  int _trebDb = 0;
  Biquad _bass;
  Biquad _mid;
  Biquad _treb;

  void reset() { _bass.reset(); _mid.reset(); _treb.reset(); }

  static float dbToA(float db) { return powf(10.0f, db / 40.0f); } // sqrt for some formulas; use standard

  // RBJ cookbook
  void makeLowShelf(Biquad &bq, float fs, float freq, float gainDb, float S=1.0f) {
    float A = powf(10.0f, gainDb/40.0f);
    float w0 = 2.0f * (float)M_PI * freq / fs;
    float cw = cosf(w0); float sw = sinf(w0);
    float alpha = sw/2.0f * sqrtf((A + 1.0f/A) * (1.0f/S - 1.0f) + 2.0f);
    float b0 =    A*((A+1) - (A-1)*cw + 2*sqrtf(A)*alpha);
    float b1 =  2*A*((A-1) - (A+1)*cw);
    float b2 =    A*((A+1) - (A-1)*cw - 2*sqrtf(A)*alpha);
    float a0 =       (A+1) + (A-1)*cw + 2*sqrtf(A)*alpha;
    float a1 =   -2*((A-1) + (A+1)*cw);
    float a2 =       (A+1) + (A-1)*cw - 2*sqrtf(A)*alpha;
    bq.b0=b0/a0; bq.b1=b1/a0; bq.b2=b2/a0; bq.a1=a1/a0; bq.a2=a2/a0;
  }

  void makeHighShelf(Biquad &bq, float fs, float freq, float gainDb, float S=1.0f) {
    float A = powf(10.0f, gainDb/40.0f);
    float w0 = 2.0f * (float)M_PI * freq / fs;
    float cw = cosf(w0); float sw = sinf(w0);
    float alpha = sw/2.0f * sqrtf((A + 1.0f/A) * (1.0f/S - 1.0f) + 2.0f);
    float b0 =    A*((A+1) + (A-1)*cw + 2*sqrtf(A)*alpha);
    float b1 = -2*A*((A-1) + (A+1)*cw);
    float b2 =    A*((A+1) + (A-1)*cw - 2*sqrtf(A)*alpha);
    float a0 =       (A+1) - (A-1)*cw + 2*sqrtf(A)*alpha;
    float a1 =    2*((A-1) - (A+1)*cw);
    float a2 =       (A+1) - (A-1)*cw - 2*sqrtf(A)*alpha;
    bq.b0=b0/a0; bq.b1=b1/a0; bq.b2=b2/a0; bq.a1=a1/a0; bq.a2=a2/a0;
  }

  void makePeaking(Biquad &bq, float fs, float freq, float gainDb, float Q=1.0f) {
    float A = powf(10.0f, gainDb/40.0f);
    float w0 = 2.0f * (float)M_PI * freq / fs;
    float cw = cosf(w0); float sw = sinf(w0);
    float alpha = sw/(2.0f*Q);
    float b0 = 1 + alpha*A;
    float b1 = -2*cw;
    float b2 = 1 - alpha*A;
    float a0 = 1 + alpha/A;
    float a1 = -2*cw;
    float a2 = 1 - alpha/A;
    bq.b0=b0/a0; bq.b1=b1/a0; bq.b2=b2/a0; bq.a1=a1/a0; bq.a2=a2/a0;
  }

  void recalc() {
    float fs = (float)_sampleRate;
    if (fs < 8000) fs = 44100;
    if (_bassDb == 0) { _bass.b0=1; _bass.b1=_bass.b2=_bass.a1=_bass.a2=0; }
    else makeLowShelf(_bass, fs, 120.0f, (float)_bassDb, 0.9f);
    if (_midDb == 0) { _mid.b0=1; _mid.b1=_mid.b2=_mid.a1=_mid.a2=0; }
    else makePeaking(_mid, fs, 1000.0f, (float)_midDb, 1.0f);
    if (_trebDb == 0) { _treb.b0=1; _treb.b1=_treb.b2=_treb.a1=_treb.a2=0; }
    else makeHighShelf(_treb, fs, 8000.0f, (float)_trebDb, 0.9f);
  }

  inline int16_t process(int16_t in, int ch) {
    // bypass when flat
    if (_bassDb == 0 && _midDb == 0 && _trebDb == 0) return in;
    float x = (float)in;
    x = _bass.process(x, ch);
    x = _mid.process(x, ch);
    x = _treb.process(x, ch);
    if (x > 32767.0f) x = 32767.0f;
    if (x < -32768.0f) x = -32768.0f;
    return (int16_t)x;
  }
};
