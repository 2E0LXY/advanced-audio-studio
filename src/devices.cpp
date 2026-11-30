#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmdeviceapi.h>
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
