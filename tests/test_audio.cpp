// Host tests for the portable audio code.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "dsp.h"
#include "pcm_buffer.h"

#define CHECK(c) do { if (!(c)) { std::printf("FAILED line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)

static void bufferWrapsAndSplitsTracks() {
  std::vector<uint8_t> storage(64), in(48), out(64);
  PcmBuffer b(storage.data(), storage.size());
  size_t hash = 0;
  for (size_t i = 0; i < in.size(); i++) in[i] = static_cast<uint8_t>(i);

  for (int round = 0; round < 10; round++) {
    CHECK(b.write(in.data(), 24, 1) == 24);
    CHECK(b.write(in.data() + 24, 16, 2) == 16);
    CHECK(b.read(out.data(), 64, hash) == 24 && hash == 1);
    CHECK(std::memcmp(out.data(), in.data(), 24) == 0);
    CHECK(b.read(out.data(), 64, hash) == 16 && hash == 2);
    CHECK(std::memcmp(out.data(), in.data() + 24, 16) == 0);
  }
  CHECK(b.write(in.data(), 48, 3) == 48);
  CHECK(b.write(in.data(), 48, 3) == 16);  // only what fits
  CHECK(b.write(in.data(), 8, 3) == 0);
  b.clear();
  CHECK(b.used() == 0 && b.read(out.data(), 64, hash) == 0);
  CHECK(b.write(in.data(), 7, 4) == 0);  // never a partial frame
}

static void unityIsBitExact() {
  dsp::Processor p;
  std::vector<int32_t> in(4096), out(4096);
  for (size_t i = 0; i < in.size(); i++) {
    in[i] = static_cast<int32_t>(static_cast<uint32_t>(i * 2654435761u) & 0xFFFFFF80u);
  }
  p.process(in.data(), out.data(), 2048, 32);  // fade in
  p.process(in.data(), out.data(), 2048, 32);
  CHECK(std::memcmp(in.data(), out.data(), in.size() * sizeof(int32_t)) == 0);
}

static void volumeMuteAndClipping() {
  CHECK(dsp::volumeToGain(0) == 0.0f);
  CHECK(dsp::volumeToGain(65535) == 1.0f);
  CHECK(dsp::volumeToGain(32768) < 0.04f && dsp::volumeToGain(32768) > 0.02f);

  dsp::Processor p;
  std::vector<int32_t> in(4096, INT32_MAX), out32(4096);
  std::vector<int16_t> out16(4096);
  p.process(in.data(), out16.data(), 2048, 16);
  CHECK(out16.back() == 32767);
  p.process(in.data(), out32.data(), 2048, 32);
  CHECK(out32.back() > 2147480000);
  p.setMuted(true);
  CHECK(!p.silent());
  p.process(in.data(), out32.data(), 2048, 32);
  CHECK(p.silent() && out32.back() == 0);
}

int main() {
  bufferWrapsAndSplitsTracks();
  unityIsBitExact();
  volumeMuteAndClipping();
  std::puts("All audio tests passed");
}
