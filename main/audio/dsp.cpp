#include "dsp.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dsp {
namespace {
// Full-scale change takes about 20 ms at 44.1 kHz, so volume steps don't click.
constexpr float RAMP_PER_FRAME = 1.0f / 882.0f;
// Largest float below 2^31.
constexpr float Q31_MAX = 2147483520.0f;
constexpr float Q31_MIN = -2147483648.0f;
}  // namespace

float volumeToGain(uint32_t volume, float rangeDb) {
  if (volume == 0) return 0.0f;
  float position = std::min<uint32_t>(volume, 65535) / 65535.0f;
  return std::pow(10.0f, (position - 1.0f) * rangeDb / 20.0f);
}

void Processor::setTrimDb(float db) {
  trim_ = std::pow(10.0f, std::min(db, 0.0f) / 20.0f);
}

// Triangular dither, +/-1 LSB peak, for the 16-bit output.
float Processor::dither() {
  auto next = [this] {
    seed_ ^= seed_ << 13;
    seed_ ^= seed_ >> 17;
    seed_ ^= seed_ << 5;
    return static_cast<float>(seed_ >> 16) / 65536.0f;
  };
  float a = next();
  return a - next();
}

void Processor::process(const int32_t* in, void* out, size_t frames, int outBits) {
  eq::Equalizer& equalizer = eq::instance();
  const float target = muted_ ? 0.0f : gain_ * trim_;
  const auto mode = static_cast<Channels>(channels_.load());
  const bool eqActive = equalizer.update();

  if (outBits == 32 && !eqActive && mode == Channels::Stereo && target == 1.0f &&
      current_ == 1.0f) {
    std::memcpy(out, in, frames * 2 * sizeof(int32_t));
    return;
  }

  auto* out32 = static_cast<int32_t*>(out);
  auto* out16 = static_cast<int16_t*>(out);
  uint32_t clipped = 0;

  for (size_t done = 0; done < frames;) {
    const size_t n = std::min(frames - done, BLOCK_FRAMES);
    for (size_t i = 0; i < n; i++) {
      float left = static_cast<float>(in[2 * (done + i)]);
      float right = static_cast<float>(in[2 * (done + i) + 1]);
      if (mode == Channels::Mono) {
        left = right = 0.5f * (left + right);
      } else if (mode == Channels::Swapped) {
        std::swap(left, right);
      }
      work_[2 * i] = left;
      work_[2 * i + 1] = right;
    }
    if (eqActive) equalizer.process(work_, n * 2);

    for (size_t i = 0; i < n; i++) {
      if (current_ < target) {
        current_ = std::min(target, current_ + RAMP_PER_FRAME);
      } else if (current_ > target) {
        current_ = std::max(target, current_ - RAMP_PER_FRAME);
      }
      for (int ch = 0; ch < 2; ch++) {
        float v = work_[2 * i + ch] * current_;
        size_t at = 2 * (done + i) + ch;
        if (outBits == 32) {
          if (v > Q31_MAX) { v = Q31_MAX; clipped++; }
          if (v < Q31_MIN) { v = Q31_MIN; clipped++; }
          out32[at] = static_cast<int32_t>(v);
        } else {
          float s = v / 65536.0f;
          if (current_ > 0.0f) s += dither();
          long q = std::lrintf(s);
          if (q > 32767) { q = 32767; clipped++; }
          if (q < -32768) { q = -32768; clipped++; }
          out16[at] = static_cast<int16_t>(q);
        }
      }
    }
    done += n;
  }
  if (clipped) clipped_ += clipped;
}

}  // namespace dsp
