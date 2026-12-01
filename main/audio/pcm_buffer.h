#pragma once
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>

// Byte ring between the decoder and the I2S task. Holds whole stereo frames of
// 32-bit samples (8 bytes) and remembers where each track begins, so the player can
// report the moment a new track actually reaches the output.
class PcmBuffer {
 public:
  static constexpr size_t FRAME_BYTES = 8;

  // `storage` is owned by the caller (PSRAM on the device).
  PcmBuffer(uint8_t* storage, size_t capacity);

  // Returns the number of bytes taken, which is 0 when full.
  size_t write(const uint8_t* data, size_t bytes, size_t trackHash);

  // Reads up to `maxBytes`, never across a track boundary. `trackHash` receives the
  // hash of the track the returned data belongs to.
  size_t read(uint8_t* dst, size_t maxBytes, size_t& trackHash);

  void clear();
  size_t used() const;
  size_t capacity() const { return capacity_; }

 private:
  struct Marker {
    uint64_t position;
    size_t hash;
  };

  uint8_t* storage_;
  size_t capacity_;
  mutable std::mutex mutex_;
  uint64_t written_ = 0;
  uint64_t read_ = 0;
  size_t writeHash_ = 0;
  size_t readHash_ = 0;
  bool haveWriteHash_ = false;
  std::deque<Marker> markers_;
};
