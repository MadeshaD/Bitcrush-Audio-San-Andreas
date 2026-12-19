#pragma once
#include "dsp.hpp"
#include <atomic>

namespace psxa {
// A render thread owns the DSP and the current GetBuffer lease. Control threads
// only publish a reset generation. Stop/Start is a pause, not a flush.
class Packets {
    DSP dsp;
    History checkpoint{};
    std::atomic<unsigned> generation{0};
    unsigned observed = 0;
    unsigned char* data = nullptr;
    unsigned capacity = 0, staged = 0;

    void clear() {
        data = nullptr;
        capacity = staged = 0;
    }
    void sync() {
        unsigned current = generation.load(std::memory_order_acquire);
        if (current != observed) {
            observed = current;
            discard();
        }
    }

  public:
    Packets(Format f, Settings s) : dsp(f, s) {}
    void invalidate() { generation.fetch_add(1, std::memory_order_release); }
    void discard() {
        clear();
        dsp.reset();
    }
    void acquire(unsigned char* ptr, unsigned count) {
        sync();
        if (!count)
            return;
        // A new successful GetBuffer supersedes an uncommitted packet.
        if (staged)
            dsp.restore(checkpoint);
        clear();
        data = ptr;
        capacity = ptr ? count : 0;
    }
    void prepare(unsigned count, unsigned flags) {
        sync();
        if (!count || flags || count > capacity || !data)
            return;
        checkpoint = dsp.history();
        dsp.process(data, count);
        // A failed ReleaseBuffer may be retried. Never process in-place twice or
        // dereference the submitted pointer on the retry.
        data = nullptr;
        staged = count;
    }
    // Only valid after a successful ReleaseBuffer. Return committed DSP frames.
    unsigned commit(unsigned count, unsigned flags) {
        unsigned processed = 0;
        if (count == 0) {
            if (staged)
                dsp.restore(checkpoint);
        } else if (!flags && count == staged)
            processed = count;
        else
            dsp.reset(); // SILENT, or accepted unprocessed data
        clear();
        return processed;
    }
};
} // namespace psxa
