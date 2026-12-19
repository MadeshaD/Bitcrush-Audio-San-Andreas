#pragma once
#include "dsp.hpp"
namespace audio {
inline psxa::Format parse(const WAVEFORMATEX* w) {
    if (!w)
        return {};
    unsigned tag = w->wFormatTag;
    if (tag == WAVE_FORMAT_EXTENSIBLE) {
        if (w->cbSize < sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))
            return {};
        auto* x = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(w);
        if (x->Samples.wValidBitsPerSample != w->wBitsPerSample)
            return {};
        if (IsEqualGUID(x->SubFormat, KSDATAFORMAT_SUBTYPE_PCM))
            tag = WAVE_FORMAT_PCM;
        else if (IsEqualGUID(x->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT))
            tag = WAVE_FORMAT_IEEE_FLOAT;
        else
            return {};
    }
    if (tag != WAVE_FORMAT_PCM && tag != WAVE_FORMAT_IEEE_FLOAT)
        return {};
    psxa::Format f{w->nSamplesPerSec, w->nChannels, w->wBitsPerSample, tag == WAVE_FORMAT_IEEE_FLOAT};
    if (!f.valid() || w->nBlockAlign != f.channels * f.bytes() ||
        w->nAvgBytesPerSec != w->nSamplesPerSec * w->nBlockAlign)
        return {};
    return f;
}
} // namespace audio
