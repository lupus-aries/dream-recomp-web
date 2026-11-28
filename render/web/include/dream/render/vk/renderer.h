// The web backend (WebGL2 in a worker). It keeps the Vulkan backend's class names and namespace so
// the launcher builds unchanged; only what the launcher calls is here. The frame is drawn into an
// offscreen framebuffer and read back, exactly as the Vulkan backend does, and the window is the
// page: input and the displayed picture cross to the browser's main thread through shared memory
// (render/web/src/window.cpp, render/web/shell/dcweb.js).
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "dream/render/display_list.h"
#include "dream/render/fog.h"
#include "dream/render/texture.h"

namespace dream::render::vk {

struct DeviceCapabilities {
    std::string device_name = "WebGL2";
};

// Owns the WebGL2 context of the worker's OffscreenCanvas.
class Context {
public:
    bool create();
    const DeviceCapabilities& caps() const noexcept { return caps_; }
    const std::string& error() const noexcept { return error_; }

private:
    DeviceCapabilities caps_;
    std::string error_;
    int handle_ = 0;
};

struct Extent {
    std::uint32_t width = 0, height = 0;
};

struct FrameGeometry {
    float left = 0, top = 0;
    float width = 640, height = 480;
    float alpha_ref = 1.0f / 255.0f;
    FogSettings fog;
};

class TextureCache {
public:
    TextureCache() = default;
    ~TextureCache();
    TextureCache(const TextureCache&) = delete;
    TextureCache& operator=(const TextureCache&) = delete;

    void set_memory(const std::uint8_t* vram, std::size_t vram_size,
                    const std::uint32_t* palette_ram, PaletteFormat palette_format);
    void invalidate();
    bool set_palette(const std::uint32_t* palette_ram, PaletteFormat format);
    std::size_t invalidate_range(std::uint32_t begin, std::uint32_t end);
    // The GL texture for a polygon, or 0 when it cannot be decoded.
    unsigned get(std::uint32_t tcw, std::uint32_t tsp, bool tiled);

    std::size_t size() const noexcept { return entries_.size(); }
    std::uint32_t decoded = 0, failed = 0, hits = 0, overwritten = 0;

private:
    struct Entry {
        unsigned texture = 0;
        TextureInfo info;
    };
    std::unordered_map<std::uint64_t, Entry> entries_;
    const std::uint8_t* vram_ = nullptr;
    std::size_t vram_size_ = 0;
    std::uint32_t palette_[1024]{};
};

class Renderer {
public:
    bool create(Context& ctx, int render_pass);
    void set_memory(const std::uint8_t* vram, std::size_t vram_size,
                    const std::uint32_t* palette_ram, PaletteFormat palette_format);
    TextureCache& textures() noexcept { return textures_; }
    // Draws one decoded frame into the bound framebuffer.
    void draw(const Frame& frame, const FrameGeometry& geometry);
    bool draw_all_lists = false;

    const std::string& error() const noexcept { return error_; }
    std::uint32_t drawn_polygons = 0, drawn_vertices = 0, pipelines = 0, textured_polygons = 0,
                  blended_polygons = 0, punch_through_polygons = 0;

private:
    TextureCache textures_;
    unsigned program_ = 0, vao_ = 0, vbo_ = 0, fog_ubo_ = 0, white_ = 0;
    int u_scale_ = -1, u_offset_ = -1, u_mode_ = -1, u_alpha_ref_ = -1, u_clip_ = -1,
        u_clip_mode_ = -1;
    std::vector<float> staging_;
    std::string error_;
};

class Offscreen {
public:
    bool create(Context& ctx, std::uint32_t width, std::uint32_t height);
    int render_pass() const noexcept { return 0; }
    std::uint32_t width() const noexcept { return width_; }
    std::uint32_t height() const noexcept { return height_; }
    bool render(Renderer& renderer, const Frame& frame, const FrameGeometry& geometry);
    const std::uint32_t* pixels() const noexcept {
        return have_pixels_ ? pixels_.data() : nullptr;
    }
    const std::string& error() const noexcept { return error_; }
    std::uint64_t frames = 0;

private:
    unsigned fbo_ = 0, colour_ = 0, depth_ = 0;
    std::uint32_t width_ = 0, height_ = 0;
    std::vector<std::uint32_t> pixels_;
    bool have_pixels_ = false;
    std::string error_;
};

}  // namespace dream::render::vk
