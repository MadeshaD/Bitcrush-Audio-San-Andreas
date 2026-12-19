#pragma once
#include "client.hpp"
#include "patch.hpp"

namespace audio {
using ActivateFn = HRESULT(STDMETHODCALLTYPE*)(IMMDevice*, REFIID, DWORD, PROPVARIANT*, void**);
inline ActivateFn previous = nullptr;

inline HRESULT STDMETHODCALLTYPE activate(IMMDevice* device, REFIID id, DWORD context, PROPVARIANT* params,
                                          void** out) {
    HRESULT hr = previous(device, id, context, params, out);
    if (FAILED(hr) || !out || !*out ||
        !(id == __uuidof(IAudioClient) || id == __uuidof(IAudioClient2) || id == __uuidof(IAudioClient3)))
        return hr;
    IMMEndpoint* endpoint = nullptr;
    EDataFlow flow = eCapture;
    if (FAILED(device->QueryInterface(__uuidof(IMMEndpoint), reinterpret_cast<void**>(&endpoint))) ||
        !endpoint)
        return hr;
    auto direction = endpoint->GetDataFlow(&flow);
    endpoint->Release();
    if (FAILED(direction) || flow != eRender)
        return hr;

    auto* requested = static_cast<IUnknown*>(*out);
    IAudioClient* base = nullptr;
    if (FAILED(requested->QueryInterface(__uuidof(IAudioClient), reinterpret_cast<void**>(&base))) || !base)
        return hr;
    auto* proxy = Client::create(base);
    if (!proxy) {
        base->Release();
        return hr;
    }
    void* result = nullptr;
    HRESULT wrapped = proxy->QueryInterface(id, &result);
    proxy->Release();
    if (SUCCEEDED(wrapped)) {
        requested->Release();
        *out = result;
    }
    return hr;
}
inline bool connect(IMMDevice* device) {
    auto** slot = *reinterpret_cast<void***>(device) + 3;
    auto* next = *slot;
    if (!patch::mapped(reinterpret_cast<uintptr_t>(next), 1, true, false) ||
        next == reinterpret_cast<void*>(&activate) || !patch::pin(slot))
        return false;
    // Remember a preceding wrapper instead of looking up a "clean" system method.
    previous = reinterpret_cast<ActivateFn>(next);
    return patch::swap(slot, next, reinterpret_cast<void*>(&activate));
}
inline bool install() {
    HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE)
        return false;
    IMMDeviceEnumerator* en = nullptr;
    IMMDevice* device = nullptr;
    bool ok = false;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                   __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&en))) &&
        en) {
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eMultimedia, &device)) && device) {
            ok = connect(device);
            device->Release();
        }
        en->Release();
    }
    if (SUCCEEDED(com))
        CoUninitialize();
    return ok;
}
} // namespace audio
