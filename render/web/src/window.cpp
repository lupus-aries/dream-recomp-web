// The page side of the web backend (see window.h): input in, frames out, both through structs in
// shared wasm memory whose addresses the page asks for once.
#include <emscripten/emscripten.h>

#include <atomic>
#include <cstring>
#include <vector>

#include "dream/render/vk/window.h"

namespace {

// Written by the page (dcweb.js) on its own thread, read here at every vertical blank.
struct Input {
    float pad[dream::render::kPadControlCount];  // 0..1 per PadControl
    std::uint32_t controls;                      // bit per Control
    std::uint32_t quit;
};
Input g_input{};

// Read by the page on requestAnimationFrame. `seq` changes after a frame is complete.
struct FrameOut {
    std::atomic<std::uint32_t> seq;
    std::uint32_t width, height;
    std::uint32_t* pixels;  // RGBA8888, row 0 at the top
};
FrameOut g_frame{};
std::vector<std::uint32_t> g_buffers[2];
unsigned g_back = 0;

}  // namespace

extern "C" {
EMSCRIPTEN_KEEPALIVE void* dcweb_input() {
    return &g_input;
}
EMSCRIPTEN_KEEPALIVE void* dcweb_frame() {
    return &g_frame;
}
}

namespace dream::render::vk {

bool Window::create(const char*, int, int, bool) {
    if (!ctx_.create()) {
        error_ = ctx_.error();
        return false;
    }
    return true;
}

bool Window::poll() {
    const std::uint32_t now = __atomic_load_n(&g_input.controls, __ATOMIC_RELAXED);
    pressed_ = now & ~held_;
    held_ = now;
    return __atomic_load_n(&g_input.quit, __ATOMIC_RELAXED) == 0;
}

bool Window::held(Control c) const noexcept {
    return (held_ >> static_cast<unsigned>(c)) & 1u;
}
bool Window::pressed(Control c) const noexcept {
    return (pressed_ >> static_cast<unsigned>(c)) & 1u;
}
bool Window::pad_held(PadControl c) const noexcept {
    return pad_value(c) > 0.5f;
}
float Window::pad_value(PadControl c) const noexcept {
    return g_input.pad[static_cast<unsigned>(c)];
}

bool Presenter::upload(
    const std::uint32_t* rgba, std::uint32_t width, std::uint32_t height,
    const std::function<void(std::uint32_t*, std::uint32_t, std::uint32_t)>& decorate) {
    std::vector<std::uint32_t>& b = g_buffers[g_back];
    b.assign(rgba, rgba + static_cast<std::size_t>(width) * height);
    if (decorate)
        decorate(b.data(), width, height);
    g_frame.width = width;
    g_frame.height = height;
    g_frame.pixels = b.data();
    g_frame.seq.fetch_add(1, std::memory_order_release);
    g_back ^= 1u;
    return true;
}

}  // namespace dream::render::vk
