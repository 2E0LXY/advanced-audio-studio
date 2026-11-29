#pragma once
#ifndef _WIN32
#error "wasapi_engine is Windows-only"
#endif

#include "../core/chain.hpp"
#include "ring_buffer.hpp"

#include <atomic>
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

    // Set by worker threads if a device disappears or an unrecoverable error occurs.
    bool failed() const { return failed_.load(); }
    std::string lastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d_;

    Chain chain_;
    RingBuffer ring_;
    RingBuffer tap_{1 << 15};
    std::atomic<bool> running_{false}, failed_{false};
    std::atomic<float> inPeak_{0.0f}, outPeak_{0.0f};
};

} // namespace aas
