#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "Equalizer.h"

// Volume, trim, channel mixing, EQ and the final word-length conversion.
// With EQ off, stereo mode and unity gain, 32-bit output is a straight copy of the
// decoder's samples.
namespace dsp {

enum class Channels : int { Stereo = 0, Mono = 1, Swapped = 2 };

// Spotify volume (0..65535) to a linear gain, spread over `rangeDb` decibels.
float volumeToGain(uint32_t volume, float rangeDb = 60.0f);

class Processor {
 public:
  // Thread safe setters.
  void setGain(float gain) { gain_ = gain; }
  void setTrimDb(float db);
  void setChannels(Channels c) { channels_ = static_cast<int>(c); }
  void setMuted(bool muted) { muted_ = muted; }  // ramps down for pause

  // True once a requested mute has fully faded out.
  bool silent() const { return muted_ && current_ == 0.0f; }
  uint32_t clippedSamples() const { return clipped_; }

  // `in` holds `frames` stereo Q31 frames. `out` receives int32_t or int16_t
  // frames depending on `outBits` (32 or 16). Audio thread only.
  void process(const int32_t* in, void* out, size_t frames, int outBits);

 private:
  static constexpr size_t BLOCK_FRAMES = 128;
  float dither();

  std::atomic<float> gain_{1.0f};
  std::atomic<float> trim_{1.0f};
  std::atomic<int> channels_{0};
  std::atomic<bool> muted_{false};
  std::atomic<uint32_t> clipped_{0};
  float current_ = 0.0f;  // starts silent and ramps in
  uint32_t seed_ = 0x12345678;
  float work_[BLOCK_FRAMES * 2];
};

}  // namespace dsp
