#include "pcm_buffer.h"

#include <algorithm>
#include <cstring>

PcmBuffer::PcmBuffer(uint8_t* storage, size_t capacity)
    : storage_(storage), capacity_(capacity - capacity % FRAME_BYTES) {}

size_t PcmBuffer::write(const uint8_t* data, size_t bytes, size_t trackHash) {
  std::lock_guard<std::mutex> lock(mutex_);
  size_t free = capacity_ - static_cast<size_t>(written_ - read_);
  size_t n = std::min(bytes, free);
  n -= n % FRAME_BYTES;
  if (n == 0) return 0;

  if (!haveWriteHash_ || trackHash != writeHash_) {
    markers_.push_back({written_, trackHash});
    writeHash_ = trackHash;
    haveWriteHash_ = true;
  }

  size_t at = static_cast<size_t>(written_ % capacity_);
  size_t first = std::min(n, capacity_ - at);
  std::memcpy(storage_ + at, data, first);
  std::memcpy(storage_, data + first, n - first);
  written_ += n;
  return n;
}

size_t PcmBuffer::read(uint8_t* dst, size_t maxBytes, size_t& trackHash) {
  std::lock_guard<std::mutex> lock(mutex_);
  while (!markers_.empty() && markers_.front().position <= read_) {
    readHash_ = markers_.front().hash;
    markers_.pop_front();
  }
  trackHash = readHash_;

  size_t n = std::min(maxBytes, static_cast<size_t>(written_ - read_));
  if (!markers_.empty()) {
    n = std::min(n, static_cast<size_t>(markers_.front().position - read_));
  }
  n -= n % FRAME_BYTES;
  if (n == 0) return 0;

  size_t at = static_cast<size_t>(read_ % capacity_);
  size_t first = std::min(n, capacity_ - at);
  std::memcpy(dst, storage_ + at, first);
  std::memcpy(dst + first, storage_, n - first);
  read_ += n;
  return n;
}

void PcmBuffer::clear() {
  std::lock_guard<std::mutex> lock(mutex_);
  read_ = written_;
  markers_.clear();
  haveWriteHash_ = false;
}

size_t PcmBuffer::used() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return static_cast<size_t>(written_ - read_);
}
