#pragma once
#ifndef _WIN32
#error "wasapi_engine is Windows-only"
#endif

#include "../core/chain.hpp"
#include "ring_buffer.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace aas {

struct DeviceInfo {
    std::wstring id;
    std::wstring name;
    bool isDefault = false;
};

// Captures from one endpoint, runs the Chain, renders to another endpoint (shared mode, float32 stereo 48 kHz;
// Windows converts to/from the device mix format).
class WasapiEngine {
public:
    WasapiEngine();
    ~WasapiEngine();

    static std::vector<DeviceInfo> listDevices(bool capture);

    // Empty id = default device. Returns false and fills `error` on failure.
    bool start(const std::wstring& captureId, const std::wstring& renderId, std::string& error);
    void stop();
    bool running() const { return running_.load(); }

    Chain& chain() { return chain_; }

    // Peak levels (linear 0..1) since last call; resets to zero.
    float takeInputPeak() { return inPeak_.exchange(0.0f); }
    float takeOutputPeak() { return outPeak_.exchange(0.0f); }

    // Mono copy of the processed output for analysis. UI thread only; returns samples read.
    std::size_t readTap(float* dst, std::size_t n) { return tap_.read(dst, n); }
    // Per-channel detection taps (0 = left, 1 = right). Unlike the mono visual tap these cannot cancel
    // out-of-phase content, so feedback analysis uses them.
    std::size_t readChannelTap(int ch, float* dst, std::size_t n) { return (ch == 0 ? tapL_ : tapR_).read(dst, n); }

    // Glitch statistics since start(): render callbacks that ran dry, and samples dropped to bound latency
    // (capture/render clock drift). Non-zero values mean audible glitches are possible.
    std::uint32_t underruns() const { return underruns_.load(); }
    std::uint32_t droppedSamples() const { return droppedSamples_.load(); }

    // Set by worker threads if a device disappears or an unrecoverable error occurs.
    bool failed() const { return failed_.load(); }
    std::string lastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d_;

    Chain chain_;
    RingBuffer ring_;
    RingBuffer tap_{1 << 15};
    RingBuffer tapL_{1 << 15}, tapR_{1 << 15};
    std::atomic<bool> running_{false}, failed_{false};
    std::atomic<float> inPeak_{0.0f}, outPeak_{0.0f};
    std::atomic<std::uint32_t> underruns_{0}, droppedSamples_{0};
};

} // namespace aas
