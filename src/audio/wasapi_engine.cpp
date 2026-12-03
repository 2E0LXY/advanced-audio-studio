#include "wasapi_engine.hpp"

#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <initguid.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

using Microsoft::WRL::ComPtr;

namespace aas {

namespace {

constexpr int kRate = 48000;
constexpr int kChannels = 2;
constexpr REFERENCE_TIME kBufferHns = 200000; // 20 ms
// Capture scratch is allocated once, before the thread loop, so no heap allocation happens while audio runs.
constexpr UINT32 kMaxChunkFrames = 8192;
// Capture and render endpoints run on independent clocks, so the ring between them drifts. Latency is
// bounded: above the high-water mark the oldest audio is dropped down to the target fill (counted).
constexpr std::size_t kHighWaterSamples = kRate * kChannels * 60 / 1000; // 60 ms
constexpr std::size_t kTargetSamples = kRate * kChannels * 30 / 1000;    // 30 ms

WAVEFORMATEXTENSIBLE makeFormat() {
    WAVEFORMATEXTENSIBLE f{};
    f.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    f.Format.nChannels = kChannels;
    f.Format.nSamplesPerSec = kRate;
    f.Format.wBitsPerSample = 32;
    f.Format.nBlockAlign = static_cast<WORD>(kChannels * 4);
    f.Format.nAvgBytesPerSec = kRate * f.Format.nBlockAlign;
    f.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    f.Samples.wValidBitsPerSample = 32;
    f.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    f.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
    return f;
}

std::string hrMsg(const char* what, HRESULT hr) {
    char b[128];
    std::snprintf(b, sizeof b, "%s failed (0x%08lX)", what, static_cast<unsigned long>(hr));
    return b;
}

struct ComScope {
    HRESULT hr;
    ComScope() : hr(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComScope() { if (SUCCEEDED(hr)) CoUninitialize(); }
};

struct MmcssScope {
    HANDLE h;
    DWORD idx = 0;
    MmcssScope() : h(AvSetMmThreadCharacteristicsW(L"Pro Audio", &idx)) {}
    ~MmcssScope() { if (h) AvRevertMmThreadCharacteristics(h); }
};

struct EventHandle {
    HANDLE h = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ~EventHandle() { if (h) CloseHandle(h); }
};

} // namespace

struct WasapiEngine::Impl {
    ComPtr<IAudioClient> capClient, renClient;
    ComPtr<IAudioCaptureClient> capSvc;
    ComPtr<IAudioRenderClient> renSvc;
    EventHandle capEvt, renEvt, stopEvt;
    UINT32 renFrames = 0;
    std::thread capThread, renThread;
    mutable std::mutex errMtx;
    std::string err;
};

WasapiEngine::WasapiEngine() : d_(std::make_unique<Impl>()), chain_(kRate) {}
WasapiEngine::~WasapiEngine() { stop(); }

std::string WasapiEngine::lastError() const {
    std::lock_guard<std::mutex> lk(d_->errMtx);
    return d_->err;
}

std::vector<DeviceInfo> WasapiEngine::listDevices(bool capture) {
    std::vector<DeviceInfo> out;
    ComScope com;
    ComPtr<IMMDeviceEnumerator> en;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&en))))
        return out;
    const EDataFlow flow = capture ? eCapture : eRender;

    std::wstring defId;
    ComPtr<IMMDevice> def;
    if (SUCCEEDED(en->GetDefaultAudioEndpoint(flow, eConsole, &def))) {
        LPWSTR id = nullptr;
        if (SUCCEEDED(def->GetId(&id))) { defId = id; CoTaskMemFree(id); }
    }

    ComPtr<IMMDeviceCollection> coll;
    if (FAILED(en->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &coll))) return out;
    UINT n = 0;
    coll->GetCount(&n);
    for (UINT i = 0; i < n; ++i) {
        ComPtr<IMMDevice> dev;
        if (FAILED(coll->Item(i, &dev))) continue;
        LPWSTR id = nullptr;
        if (FAILED(dev->GetId(&id))) continue;
        DeviceInfo di;
        di.id = id;
        CoTaskMemFree(id);
        di.isDefault = (di.id == defId);
        ComPtr<IPropertyStore> ps;
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &ps))) {
            PROPVARIANT v;
            PropVariantInit(&v);
            if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR)
                di.name = v.pwszVal;
            PropVariantClear(&v);
        }
        out.push_back(std::move(di));
    }
    return out;
}

static HRESULT openClient(IMMDeviceEnumerator* en, EDataFlow flow, const std::wstring& id,
                          ComPtr<IAudioClient>& client) {
    ComPtr<IMMDevice> dev;
    HRESULT hr = id.empty() ? en->GetDefaultAudioEndpoint(flow, eConsole, &dev)
                            : en->GetDevice(id.c_str(), &dev);
    if (FAILED(hr)) return hr;
    return dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client);
}

bool WasapiEngine::start(const std::wstring& captureId, const std::wstring& renderId,
                         std::string& error) {
    stop();
    failed_ = false;
    d_->err.clear();

    ComScope com;
    ComPtr<IMMDeviceEnumerator> en;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  IID_PPV_ARGS(&en));
    if (FAILED(hr)) { error = hrMsg("MMDeviceEnumerator", hr); return false; }

    hr = openClient(en.Get(), eCapture, captureId, d_->capClient);
    if (FAILED(hr)) { error = hrMsg("open capture device", hr); return false; }
    hr = openClient(en.Get(), eRender, renderId, d_->renClient);
    if (FAILED(hr)) { error = hrMsg("open render device", hr); return false; }

    WAVEFORMATEXTENSIBLE fmt = makeFormat();
    const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                        AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;

    hr = d_->capClient->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, kBufferHns, 0,
                                   reinterpret_cast<WAVEFORMATEX*>(&fmt), nullptr);
    if (FAILED(hr)) { error = hrMsg("capture Initialize", hr); return false; }
    hr = d_->renClient->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, kBufferHns, 0,
                                   reinterpret_cast<WAVEFORMATEX*>(&fmt), nullptr);
    if (FAILED(hr)) { error = hrMsg("render Initialize", hr); return false; }

    if (FAILED(hr = d_->capClient->SetEventHandle(d_->capEvt.h))) { error = hrMsg("capture SetEventHandle", hr); return false; }
    if (FAILED(hr = d_->renClient->SetEventHandle(d_->renEvt.h))) { error = hrMsg("render SetEventHandle", hr); return false; }
    if (FAILED(hr = d_->capClient->GetService(IID_PPV_ARGS(&d_->capSvc)))) { error = hrMsg("IAudioCaptureClient", hr); return false; }
    if (FAILED(hr = d_->renClient->GetService(IID_PPV_ARGS(&d_->renSvc)))) { error = hrMsg("IAudioRenderClient", hr); return false; }
    if (FAILED(hr = d_->renClient->GetBufferSize(&d_->renFrames))) { error = hrMsg("GetBufferSize", hr); return false; }

    chain_.setSampleRate(kRate);
    ring_.clear();
    tap_.clear();
    tapL_.clear();
    tapR_.clear();
    underruns_ = 0;
    droppedSamples_ = 0;
    ResetEvent(d_->stopEvt.h);
    running_ = true;

    // Capture thread: read, process, push to ring.
    d_->capThread = std::thread([this] {
        ComScope c;
        MmcssScope m;
        HANDLE waits[2] = {d_->stopEvt.h, d_->capEvt.h};
        std::vector<float> tmp, mono, left, right;
        tmp.resize(static_cast<size_t>(kMaxChunkFrames) * kChannels);
        mono.resize(kMaxChunkFrames);
        left.resize(kMaxChunkFrames);
        right.resize(kMaxChunkFrames);
        while (true) {
            const DWORD w = WaitForMultipleObjects(2, waits, FALSE, 2000);
            if (w == WAIT_OBJECT_0) break;
            if (w == WAIT_TIMEOUT) continue;
            UINT32 pkt = 0;
            HRESULT h = d_->capSvc->GetNextPacketSize(&pkt);
            while (SUCCEEDED(h) && pkt > 0) {
                BYTE* data = nullptr;
                UINT32 frames = 0;
                DWORD fl = 0;
                h = d_->capSvc->GetBuffer(&data, &frames, &fl, nullptr, nullptr);
                if (FAILED(h)) break;
                // Process in bounded chunks straight from the WASAPI buffer; release it afterwards.
                const bool silent = (fl & AUDCLNT_BUFFERFLAGS_SILENT) || !data;
                for (UINT32 off = 0; off < frames; off += kMaxChunkFrames) {
                    const UINT32 n = std::min(kMaxChunkFrames, frames - off);
                    const size_t cnt = static_cast<size_t>(n) * kChannels;
                    if (silent)
                        std::fill(tmp.begin(), tmp.begin() + cnt, 0.0f);
                    else
                        std::memcpy(tmp.data(), reinterpret_cast<const float*>(data) + static_cast<size_t>(off) * kChannels,
                                    cnt * sizeof(float));

                    float ip = 0;
                    for (size_t k = 0; k < cnt; ++k) ip = std::max(ip, std::fabs(tmp[k]));
                    if (!std::isfinite(ip)) ip = 1.0f; // report non-finite input as full scale
                    float prev = inPeak_.load();
                    while (ip > prev && !inPeak_.compare_exchange_weak(prev, ip)) {}

                    chain_.process(tmp.data(), n, kChannels);

                    float op = 0;
                    for (size_t k = 0; k < cnt; ++k) op = std::max(op, std::fabs(tmp[k]));
                    prev = outPeak_.load();
                    while (op > prev && !outPeak_.compare_exchange_weak(prev, op)) {}

                    ring_.write(tmp.data(), cnt);

                    for (UINT32 i = 0; i < n; ++i) {
                        mono[i] = 0.5f * (tmp[i * kChannels] + tmp[i * kChannels + 1]);
                        left[i] = tmp[i * kChannels];
                        right[i] = tmp[i * kChannels + 1];
                    }
                    tap_.write(mono.data(), n);
                    tapL_.write(left.data(), n);
                    tapR_.write(right.data(), n);
                }
                d_->capSvc->ReleaseBuffer(frames);
                h = d_->capSvc->GetNextPacketSize(&pkt);
            }
            if (FAILED(h)) {
                std::lock_guard<std::mutex> lk(d_->errMtx);
                d_->err = hrMsg("capture stream", h);
                failed_ = true;
                break;
            }
        }
    });

    // Render thread: pull from ring, zero-fill on underrun.
    d_->renThread = std::thread([this] {
        ComScope c;
        MmcssScope m;
        HANDLE waits[2] = {d_->stopEvt.h, d_->renEvt.h};
        // Pre-fill silence so the first callback has data.
        BYTE* data = nullptr;
        if (SUCCEEDED(d_->renSvc->GetBuffer(d_->renFrames, &data)))
            d_->renSvc->ReleaseBuffer(d_->renFrames, AUDCLNT_BUFFERFLAGS_SILENT);
        d_->renClient->Start();
        d_->capClient->Start();
        while (true) {
            const DWORD w = WaitForMultipleObjects(2, waits, FALSE, 2000);
            if (w == WAIT_OBJECT_0) break;
            if (w == WAIT_TIMEOUT) continue;
            UINT32 pad = 0;
            HRESULT h = d_->renClient->GetCurrentPadding(&pad);
            if (FAILED(h)) {
                std::lock_guard<std::mutex> lk(d_->errMtx);
                d_->err = hrMsg("render stream", h);
                failed_ = true;
                break;
            }
            const UINT32 avail = d_->renFrames - pad;
            if (avail == 0) continue;
            // Bound latency: drop the oldest audio (whole frames only) if the ring has grown too deep.
            const size_t queued = ring_.readable();
            if (queued > kHighWaterSamples) {
                const size_t drop = (queued - kTargetSamples) & ~static_cast<size_t>(kChannels - 1);
                droppedSamples_ += static_cast<std::uint32_t>(ring_.discard(drop));
            }
            if (FAILED(d_->renSvc->GetBuffer(avail, &data))) continue;
            float* out = reinterpret_cast<float*>(data);
            const size_t want = static_cast<size_t>(avail) * kChannels;
            const size_t got = ring_.read(out, want);
            if (got < want) {
                std::fill(out + got, out + want, 0.0f);
                ++underruns_;
            }
            d_->renSvc->ReleaseBuffer(avail, 0);
        }
    });

    return true;
}

void WasapiEngine::stop() {
    if (!d_) return;
    const bool wasRunning = running_.exchange(false);
    if (d_->stopEvt.h) SetEvent(d_->stopEvt.h);
    if (d_->capThread.joinable()) d_->capThread.join();
    if (d_->renThread.joinable()) d_->renThread.join();
    if (wasRunning || d_->capClient || d_->renClient) {
        if (d_->capClient) d_->capClient->Stop();
        if (d_->renClient) d_->renClient->Stop();
    }
    d_->capSvc.Reset();
    d_->renSvc.Reset();
    d_->capClient.Reset();
    d_->renClient.Reset();
}

} // namespace aas
