#include "CircularBuffer.h"

#include <algorithm>
#include <cstring>

CircularBuffer::CircularBuffer(size_t dataCapacity) : storage_(dataCapacity) {}

CircularBuffer::~CircularBuffer() = default;

size_t CircularBuffer::size() const {
    std::lock_guard<std::mutex> guard(mutex_);
    return used_;
}

size_t CircularBuffer::available() const {
    std::lock_guard<std::mutex> guard(mutex_);
    return storage_.size() - used_;
}

void CircularBuffer::copyIn(size_t offset, const uint8_t *from, size_t bytes) {
    size_t first = std::min(bytes, storage_.size() - offset);
    memcpy(storage_.data() + offset, from, first);
    memcpy(storage_.data(), from + first, bytes - first);
}

void CircularBuffer::copyOut(size_t offset, uint8_t *to, size_t bytes) const {
    size_t first = std::min(bytes, storage_.size() - offset);
    memcpy(to, storage_.data() + offset, first);
    memcpy(to + first, storage_.data(), bytes - first);
}

size_t CircularBuffer::write(const uint8_t *data, size_t bytes) {
    std::lock_guard<std::mutex> guard(mutex_);
    size_t count = std::min(bytes, storage_.size() - used_);
    if (count == 0) return 0;
    size_t tail = (head_ + used_) % storage_.size();
    copyIn(tail, data, count);
    used_ += count;
    return count;
}

size_t CircularBuffer::read(uint8_t *data, size_t bytes) {
    std::lock_guard<std::mutex> guard(mutex_);
    size_t count = std::min(bytes, used_);
    if (count == 0) return 0;
    copyOut(head_, data, count);
    head_ = (head_ + count) % storage_.size();
    used_ -= count;
    return count;
}

void CircularBuffer::emptyBuffer() {
    std::lock_guard<std::mutex> guard(mutex_);
    head_ = 0;
    used_ = 0;
}
