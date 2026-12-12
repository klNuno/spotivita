#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>  // NOLINT
#include <vector>

// Fixed-size byte ring, safe to share between one writer and one reader.
// write() and read() move as many bytes as fit and return that count; they
// never wait.
class CircularBuffer {
 public:
    explicit CircularBuffer(size_t dataCapacity);
    ~CircularBuffer();
    CircularBuffer(const CircularBuffer &) = delete;
    CircularBuffer &operator=(const CircularBuffer &) = delete;

    size_t size() const;        // bytes queued
    size_t available() const;   // bytes free
    size_t capacity() const { return storage_.size(); }
    size_t write(const uint8_t *data, size_t bytes);
    size_t read(uint8_t *data, size_t bytes);
    void emptyBuffer();

 private:
    // Copies `bytes` between the ring at `offset` and `outside`, wrapping at
    // the end of storage.
    void copyIn(size_t offset, const uint8_t *from, size_t bytes);
    void copyOut(size_t offset, uint8_t *to, size_t bytes) const;

    mutable std::mutex mutex_;
    std::vector<uint8_t> storage_;
    size_t head_ = 0;   // offset of the oldest queued byte
    size_t used_ = 0;   // bytes queued from head_
};
