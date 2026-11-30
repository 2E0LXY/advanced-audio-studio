#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#include <iostream>
#include <string>
using Microsoft::WRL::ComPtr;

HRESULT list(IMMDeviceEnumerator* enumerator, EDataFlow flow) {
    ComPtr<IMMDeviceCollection> collection;
    HRESULT hr = enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection);
    if (FAILED(hr)) return hr;
    UINT count = 0;
    if (FAILED(hr = collection->GetCount(&count))) return hr;
    std::wcout << (flow == eCapture ? L"Capture" : L"Render") << L" endpoints: " << count << L"\n";
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> device;
        if (FAILED(hr = collection->Item(i, &device))) return hr;
        ComPtr<IPropertyStore> store;
        if (FAILED(hr = device->OpenPropertyStore(STGM_READ, &store))) return hr;
        PROPVARIANT name;
        PropVariantInit(&name);
        hr = store->GetValue(PKEY_Device_FriendlyName, &name);
        if (SUCCEEDED(hr) && name.vt == VT_LPWSTR && name.pwszVal)
            std::wcout << L"  " << i << L": " << name.pwszVal << L"\n";
        else std::wcout << L"  " << i << L": (unnamed)\n";
        PropVariantClear(&name);
        ComPtr<IAudioClient> client;
        hr = device->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr,
                              reinterpret_cast<void**>(client.GetAddressOf()));
        if (FAILED(hr)) {
            std::wcout << L"    Format unavailable (0x" << std::hex << hr << std::dec << L")\n";
            continue;
        }
        WAVEFORMATEX* format = nullptr;
        hr = client->GetMixFormat(&format);
        if (SUCCEEDED(hr) && format) {
            std::wcout << L"    " << format->nSamplesPerSec << L" Hz, "
                       << format->nChannels << L" channels, "
                       << format->wBitsPerSample << L" bits, tag 0x"
                       << std::hex << format->wFormatTag << std::dec << L"\n";
        } else {
            std::wcout << L"    Mix format unavailable\n";
        }
        CoTaskMemFree(format);
        REFERENCE_TIME normal = 0, minimum = 0;
        if (SUCCEEDED(client->GetDevicePeriod(&normal, &minimum))) {
            std::wcout << L"    Default period " << normal / 10000.0
                       << L" ms; minimum " << minimum / 10000.0 << L" ms\n";
        }
    }
    return S_OK;
}
int wmain() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr)) return 1;
    {
        ComPtr<IMMDeviceEnumerator> enumerator;
        hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&enumerator));
        if (SUCCEEDED(hr)) hr = list(enumerator.Get(), eCapture);
        if (SUCCEEDED(hr)) hr = list(enumerator.Get(), eRender);
    }
    CoUninitialize();
    if (FAILED(hr)) { std::wcerr << L"Endpoint discovery failed: " << std::hex << hr << L"\n"; return 2; }
    return 0;
}
