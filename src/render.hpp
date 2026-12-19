#pragma once
#include "packets.hpp"
#include <optional>

namespace audio {
// The client owns the wrapper storage. Only external service references keep
// the native render service alive. Its last Release never waits for a client reset.
class Render final : public IAudioRenderClient {
    IAudioClient* const owner;
    IAudioRenderClient* real = nullptr;
    std::optional<psxa::Packets> packets;
    SRWLOCK lock = SRWLOCK_INIT;
    ULONG refs = 0;

    void failed(HRESULT hr) {
        diag::errors.add();
        if (hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_RESOURCES_INVALIDATED ||
            hr == AUDCLNT_E_SERVICE_NOT_RUNNING || hr == AUDCLNT_E_BUFFER_ERROR ||
            hr == AUDCLNT_E_NOT_INITIALIZED)
            packets->discard();
    }

  public:
    explicit Render(IAudioClient* client) : owner(client) {}
    void configure(psxa::Format f) {
        if (f.valid())
            packets.emplace(f, config::settings);
    }
    void reset() {
        if (packets) {
            packets->invalidate();
            diag::resets.add();
        }
    }
    void wrap(void** out) {
        if (!packets || !*out)
            return;
        auto* service = static_cast<IAudioRenderClient*>(*out);
        AcquireSRWLockExclusive(&lock);
        const bool first = refs == 0;
        if (first) {
            owner->AddRef();
            real = service;
            diag::streams.add();
        } else if (real != service) {
            // A nonstandard service with distinct identity must retain its own behavior.
            ReleaseSRWLockExclusive(&lock);
            return;
        }
        ++refs;
        *out = static_cast<IAudioRenderClient*>(this);
        ReleaseSRWLockExclusive(&lock);
        if (!first)
            service->Release();
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (!out)
            return E_POINTER;
        if (id == __uuidof(IUnknown) || id == __uuidof(IAudioRenderClient)) {
            *out = static_cast<IAudioRenderClient*>(this);
            AddRef();
            return S_OK;
        }
        return real->QueryInterface(id, out);
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        AcquireSRWLockExclusive(&lock);
        ULONG result = ++refs;
        ReleaseSRWLockExclusive(&lock);
        return result;
    }
    ULONG STDMETHODCALLTYPE Release() override {
        AcquireSRWLockExclusive(&lock);
        ULONG remaining = --refs;
        auto* drop = real;
        if (!remaining) {
            real = nullptr;
            // Another GetService on this stream keeps the committed filter phase.
            packets->commit(0, 0);
        }
        ReleaseSRWLockExclusive(&lock);
        if (!remaining) {
            drop->Release();
            owner->Release();
        }
        return remaining;
    }
    HRESULT STDMETHODCALLTYPE GetBuffer(UINT32 n, BYTE** out) override {
        HRESULT hr = real->GetBuffer(n, out);
        if (hr == S_OK && n)
            packets->acquire(out ? *out : nullptr, n);
        else if (FAILED(hr))
            failed(hr);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE ReleaseBuffer(UINT32 n, DWORD flags) override {
        packets->prepare(n, flags);
        HRESULT hr = real->ReleaseBuffer(n, flags);
        if (SUCCEEDED(hr)) {
            const auto written = packets->commit(n, flags);
            if (written)
                diag::frames.add(written);
        } else {
            failed(hr);
            if (hr == AUDCLNT_E_OUT_OF_ORDER)
                packets->discard();
        }
        return hr;
    }
};
} // namespace audio
