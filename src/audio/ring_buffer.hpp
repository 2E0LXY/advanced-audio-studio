#pragma once
// Single-producer / single-consumer lock-free float ring buffer.
#include <atomic>
#include <cstddef>
#include <vector>

namespace aas {

class RingBuffer {
public:
    // Capacity must be a power of two (rounded up otherwise) so index masking is valid.
    explicit RingBuffer(std::size_t capacity = 1 << 16) : buf_(roundUp(capacity)), mask_(buf_.size() - 1) {}

    std::size_t readable() const {
        return w_.load(std::memory_order_acquire) - r_.load(std::memory_order_acquire);
    }
    std::size_t writable() const { return buf_.size() - readable(); }

    // Returns samples actually written (drops the remainder on overflow).
    std::size_t write(const float* src, std::size_t n) {
        const std::size_t w = w_.load(std::memory_order_relaxed);
        const std::size_t room = buf_.size() - (w - r_.load(std::memory_order_acquire));
        if (n > room) n = room;
        for (std::size_t i = 0; i < n; ++i) buf_[(w + i) & mask_] = src[i];
        w_.store(w + n, std::memory_order_release);
        return n;
    }

    std::size_t read(float* dst, std::size_t n) {
        const std::size_t r = r_.load(std::memory_order_relaxed);
        const std::size_t avail = w_.load(std::memory_order_acquire) - r;
        if (n > avail) n = avail;
        for (std::size_t i = 0; i < n; ++i) dst[i] = buf_[(r + i) & mask_];
        r_.store(r + n, std::memory_order_release);
        return n;
    }

    // Consumer-side only: drop up to n buffered samples without copying; returns the number dropped.
    std::size_t discard(std::size_t n) {
        const std::size_t r = r_.load(std::memory_order_relaxed);
        const std::size_t avail = w_.load(std::memory_order_acquire) - r;
        if (n > avail) n = avail;
        r_.store(r + n, std::memory_order_release);
        return n;
    }

    // Consumer-side only: discard everything currently buffered.
    void clear() { r_.store(w_.load(std::memory_order_acquire), std::memory_order_release); }

private:
    static std::size_t roundUp(std::size_t n) {
        std::size_t p = 2;
        while (p < n) p <<= 1;
        return p;
    }
    std::vector<float> buf_;
    std::size_t mask_;
    std::atomic<std::size_t> w_{0}, r_{0};
};

} // namespace aas
