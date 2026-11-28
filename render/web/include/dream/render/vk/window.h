// The page as the launcher's window (see renderer.h). The browser's main thread writes the pad and
// the launcher keys into shared memory (dcweb_input) and reads finished frames out of it
// (dcweb_frame); nothing here touches the DOM, because the guest runs on a worker.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "dream/render/input.h"
#include "dream/render/vk/renderer.h"

namespace dream::render::vk {

enum class Control : unsigned {
    Up,
    Down,
    Left,
    Right,
    A,
    B,
    X,
    Y,
    Start,
    LeftTrigger,
    RightTrigger,
    Screenshot,
    Capture,
    ToggleFps,
    Menu,
    Back,
    Count
};

class Window {
public:
    enum class PresentMode { Fifo, Mailbox, Immediate };
    void set_present_mode(PresentMode) noexcept {}

    bool create(const char* title, int width, int height, bool want_validation);
    bool poll();
    bool held(Control c) const noexcept;
    bool pressed(Control c) const noexcept;
    void set_escape_quits(bool) noexcept {}

    void set_bindings(const Bindings& b) { bindings_ = b; }
    const Bindings& bindings() const noexcept { return bindings_; }
    bool pad_held(PadControl c) const noexcept;
    float pad_value(PadControl c) const noexcept;
    const std::vector<std::string>& devices() const noexcept { return devices_; }

    // The binding screen is the hub's job on the web (its Controls page), so capture never starts.
    void begin_capture() noexcept {}
    void cancel_capture() noexcept {}
    bool take_capture(Binding&, bool&) noexcept { return false; }
    bool read_pixels(std::vector<std::uint8_t>&, std::uint32_t&, std::uint32_t&) { return false; }

    Context& context() noexcept { return ctx_; }
    int render_pass() const noexcept { return 0; }
    Extent extent() const noexcept { return {640, 480}; }
    const std::string& error() const noexcept { return error_; }

private:
    Context ctx_;
    Bindings bindings_;
    std::vector<std::string> devices_{"KEYBOARD"};
    std::uint32_t held_ = 0, pressed_ = 0;
    std::string error_;
};

// Hands finished frames to the page.
class Presenter {
public:
    bool create(Context&, int) { return true; }
    bool upload(const std::uint32_t* rgba, std::uint32_t width, std::uint32_t height,
                const std::function<void(std::uint32_t*, std::uint32_t, std::uint32_t)>&
                    decorate = {});
    bool smooth = false;
    const std::string& error() const noexcept { return error_; }

private:
    std::string error_;
};

inline std::string default_bindings_path() {
    return {};
}

}  // namespace dream::render::vk
