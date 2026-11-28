// The web build's sink (see sink.h): a ring of 16-bit stereo frames in shared wasm memory that the
// page's AudioWorklet drains (render/web/shell/dcweb.js). `stream_` only marks the sink open here.
#include <emscripten/emscripten.h>

#include <atomic>

#include "dream/audio/sink.h"

namespace {

constexpr std::uint32_t kRingFrames = 16384;  // power of two; ~370 ms at 44.1 kHz

struct Ring {
    std::uint32_t frames;
    std::uint32_t rate;
    std::atomic<std::uint32_t> write;  // in frames, free-running
    std::atomic<std::uint32_t> read;   // advanced by the worklet
    std::int16_t data[kRingFrames * 2];
};
Ring g_ring{kRingFrames, 44100, {0}, {0}, {}};

}  // namespace

extern "C" EMSCRIPTEN_KEEPALIVE void* dcweb_audio() {
    return &g_ring;
}

namespace dream::audio {

Sink::~Sink() {
    close();
}

bool Sink::open(unsigned rate) {
    rate_ = rate;
    g_ring.rate = rate;
    stream_ = reinterpret_cast<SDL_AudioStream*>(&g_ring);
    return true;
}

void Sink::close() {
    stream_ = nullptr;
}

unsigned Sink::queued_samples() const {
    return g_ring.write.load(std::memory_order_relaxed) - g_ring.read.load(std::memory_order_relaxed);
}

void Sink::push(std::int16_t left, std::int16_t right) {
    if (!stream_)
        return;
    ++pushed;
    // Ahead of the page: drop rather than let the delay grow, as the SDL sink does.
    if (queued_samples() >= kRingFrames - 1) {
        ++dropped;
        return;
    }
    const std::uint32_t w = g_ring.write.load(std::memory_order_relaxed);
    const std::uint32_t i = (w & (kRingFrames - 1)) * 2;
    g_ring.data[i] = left;
    g_ring.data[i + 1] = right;
    g_ring.write.store(w + 1, std::memory_order_release);
}

void Sink::flush() {}

}  // namespace dream::audio
