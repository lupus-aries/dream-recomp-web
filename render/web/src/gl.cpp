// WebGL2 port of render/src/vk/{renderer,texture_cache,offscreen}.cpp: same lists, same order, same
// per-strip sort, same shader. Comments there explain the why; this file only notes where GL
// differs.
#include <GLES3/gl3.h>
#include <emscripten/html5.h>

#include <algorithm>
#include <cstring>

#include "dream/render/tsp.h"
#include "dream/render/vk/renderer.h"

namespace dream::render::vk {

namespace {

constexpr std::size_t kFloatsPerVertex = 3 + 2 + 4 + 4;

const char* kVertex = R"(#version 300 es
precision highp float;
uniform vec2 u_scale;
uniform vec2 u_offset;
layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec4 in_base;
layout(location = 3) in vec4 in_offset;
out vec4 v_base;
out vec4 v_offset;
out vec3 v_uv;
out vec2 v_pos;
void main() {
    float inv_w = in_pos.z;
    v_base = in_base * inv_w;
    v_offset = in_offset * inv_w;
    v_uv = vec3(in_uv * inv_w, inv_w);
    v_pos = in_pos.xy;
    gl_Position = vec4(in_pos.xy * u_scale + u_offset, 0.0, 1.0);
}
)";

// render/shaders/geometry.frag with push constants as uniforms.
const char* kFragment = R"(#version 300 es
precision highp float;
precision highp int;
uniform int u_mode;
uniform float u_alpha_ref;
uniform vec4 u_clip;
uniform int u_clip_mode;
uniform sampler2D tex;
layout(std140) uniform Fog {
    vec4 table_colour;
    vec4 vertex_colour;
    vec4 clamp_min;
    vec4 clamp_max;
    vec4 params;
    vec4 table[64];
} fog;
in vec4 v_base;
in vec4 v_offset;
in vec3 v_uv;
in vec2 v_pos;
out vec4 o_colour;

float fog_factor(float inv_w) {
    float z = clamp(inv_w * fog.params.x, 1.0, 255.9999);
    float e = floor(log2(z));
    float m = z * 16.0 / exp2(e) - 16.0;
    int index = int(floor(m) + e * 16.0);
    vec4 pair = fog.table[index >> 1];
    vec2 entry = (index & 1) == 0 ? pair.xy : pair.zw;
    return mix(entry.x, entry.y, fract(m));
}

void main() {
    if (u_clip_mode >= 2) {
        bool inside = all(greaterThanEqual(v_pos, u_clip.xy)) && all(lessThan(v_pos, u_clip.zw));
        if (inside != (u_clip_mode == 2))
            discard;
    }
    float inv_w = v_uv.z;
    vec4 base = v_base / inv_w;
    vec4 offset_colour = v_offset / inv_w;
    if ((u_mode & 64) == 0)
        base.a = 1.0;
    vec4 colour = base;
    if ((u_mode & 4) != 0) {
        vec4 texel = texture(tex, v_uv.xy / inv_w);
        if ((u_mode & 8) != 0)
            texel.a = 1.0;
        int shading = u_mode & 3;
        if (shading == 0)
            colour = vec4(texel.rgb, texel.a);
        else if (shading == 1)
            colour = vec4(texel.rgb * base.rgb, texel.a);
        else if (shading == 2)
            colour = vec4(mix(base.rgb, texel.rgb, texel.a), base.a);
        else
            colour = vec4(texel.rgb * base.rgb, texel.a * base.a);
    }
    if ((u_mode & 16) != 0)
        colour.rgb += offset_colour.rgb;
    if ((u_mode & 512) != 0)
        colour = clamp(colour, fog.clamp_min, fog.clamp_max);
    int fog_control = (u_mode >> 7) & 3;
    if (fog_control == 0) {
        colour.rgb = mix(colour.rgb, fog.table_colour.rgb, fog_factor(inv_w));
    } else if (fog_control == 1) {
        if ((u_mode & 16) != 0)
            colour.rgb = mix(colour.rgb, fog.vertex_colour.rgb, offset_colour.a);
    } else if (fog_control == 3) {
        colour = vec4(fog.table_colour.rgb, fog_factor(inv_w));
    }
    if ((u_mode & 32) != 0 && colour.a < u_alpha_ref)
        discard;
    o_colour = clamp(colour, 0.0, 1.0);
    float w = 100000.0 * inv_w;
    gl_FragDepth = log2(1.0 + max(w, -0.999999)) / 34.0;
}
)";

constexpr std::uint32_t isp_depth_mode(std::uint32_t isp) {
    return (isp >> 29) & 7u;
}
constexpr std::uint32_t isp_cull_mode(std::uint32_t isp) {
    return (isp >> 27) & 3u;
}
constexpr std::uint32_t isp_z_write_disable(std::uint32_t isp) {
    return (isp >> 26) & 1u;
}
constexpr std::uint32_t pcw_texture(std::uint32_t p) {
    return (p >> 3) & 1u;
}
constexpr std::uint32_t pcw_offset(std::uint32_t p) {
    return (p >> 2) & 1u;
}

GLenum depth_compare(std::uint32_t mode) {
    static const GLenum ops[8] = {GL_NEVER,   GL_LESS,     GL_EQUAL,  GL_LEQUAL,
                                  GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS};
    return ops[mode & 7u];
}
GLenum src_factor(std::uint32_t i) {
    static const GLenum f[8] = {GL_ZERO,      GL_ONE,           GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR,
                                GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA,
                                GL_ONE_MINUS_DST_ALPHA};
    return f[i & 7u];
}
GLenum dst_factor(std::uint32_t i) {
    static const GLenum f[8] = {GL_ZERO,      GL_ONE,           GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR,
                                GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA,
                                GL_ONE_MINUS_DST_ALPHA};
    return f[i & 7u];
}

void unpack_colour(std::uint32_t argb, float* out) {
    out[0] = static_cast<float>((argb >> 16) & 0xFFu) / 255.0f;
    out[1] = static_cast<float>((argb >> 8) & 0xFFu) / 255.0f;
    out[2] = static_cast<float>(argb & 0xFFu) / 255.0f;
    out[3] = static_cast<float>((argb >> 24) & 0xFFu) / 255.0f;
}
void unpack_rgba(std::uint32_t rgba, float* out) {
    for (int i = 0; i < 4; ++i) out[i] = static_cast<float>((rgba >> (8 * i)) & 0xFFu) / 255.0f;
}

struct FogUniform {
    float table_colour[4];
    float vertex_colour[4];
    float clamp_min[4];
    float clamp_max[4];
    float params[4];
    float table[64][4];
};

FogUniform fog_uniform(const FogSettings& fog) {
    FogUniform u{};
    unpack_rgba(fog.table_colour, u.table_colour);
    unpack_rgba(fog.vertex_colour, u.vertex_colour);
    unpack_colour(fog.clamp_min, u.clamp_min);
    unpack_colour(fog.clamp_max, u.clamp_max);
    u.params[0] = fog.density;
    for (std::size_t i = 0; i < 128; ++i) {
        u.table[i / 2][(i & 1) * 2] = static_cast<float>(fog.factor[i]) / 255.0f;
        u.table[i / 2][(i & 1) * 2 + 1] = static_cast<float>(fog.delta[i]) / 255.0f;
    }
    return u;
}

GLenum wrap(bool clamp, bool flip, bool tiled) {
    if (clamp || !tiled)
        return GL_CLAMP_TO_EDGE;
    return flip ? GL_MIRRORED_REPEAT : GL_REPEAT;
}

GLuint compile(GLenum type, const char* src, std::string& error) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024]{};
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        error = std::string("shader: ") + log;
        glDeleteShader(s);
        return 0;
    }
    return s;
}

}  // namespace

bool Context::create() {
    if (handle_)
        return true;
    EmscriptenWebGLContextAttributes a;
    emscripten_webgl_init_context_attributes(&a);
    a.majorVersion = 2;
    a.depth = false;  // only the offscreen framebuffer is drawn into
    a.antialias = false;
    a.preserveDrawingBuffer = false;
    // The guest runs on a worker; the page transfers this canvas to it (OFFSCREENCANVASES_TO_PTHREAD).
    handle_ = emscripten_webgl_create_context("#canvas", &a);
    if (handle_ <= 0) {
        error_ = "cannot create a WebGL2 context";
        handle_ = 0;
        return false;
    }
    emscripten_webgl_make_context_current(handle_);
    if (const char* r = reinterpret_cast<const char*>(glGetString(GL_RENDERER)))
        caps_.device_name = std::string("WebGL2 ") + r;
    return true;
}

// --- textures ---------------------------------------------------------------------------------

TextureCache::~TextureCache() {
    invalidate();
}

void TextureCache::set_memory(const std::uint8_t* vram, std::size_t vram_size,
                              const std::uint32_t* palette_ram, PaletteFormat palette_format) {
    vram_ = vram;
    vram_size_ = vram_size;
    if (palette_ram)
        unpack_palette(palette_ram, palette_format, palette_);
    invalidate();
}

void TextureCache::invalidate() {
    for (auto& [key, e] : entries_)
        if (e.texture)
            glDeleteTextures(1, &e.texture);
    entries_.clear();
}

bool TextureCache::set_palette(const std::uint32_t* palette_ram, PaletteFormat format) {
    if (!palette_ram)
        return false;
    std::uint32_t unpacked[1024]{};
    unpack_palette(palette_ram, format, unpacked);
    if (std::memcmp(unpacked, palette_, sizeof palette_) == 0)
        return false;
    std::memcpy(palette_, unpacked, sizeof palette_);
    invalidate();
    return true;
}

std::size_t TextureCache::invalidate_range(std::uint32_t begin, std::uint32_t end) {
    if (end <= begin)
        return 0;
    std::size_t dropped = 0;
    for (auto it = entries_.begin(); it != entries_.end();) {
        const std::uint32_t lo = it->second.info.address;
        const std::uint32_t bytes = it->second.info.size_bytes();
        if (bytes != 0 && lo < end && begin < lo + bytes) {
            if (it->second.texture)
                glDeleteTextures(1, &it->second.texture);
            it = entries_.erase(it);
            ++dropped;
        } else {
            ++it;
        }
    }
    overwritten += static_cast<std::uint32_t>(dropped);
    return dropped;
}

unsigned TextureCache::get(std::uint32_t tcw, std::uint32_t tsp, bool tiled) {
    if (!vram_)
        return 0;
    const std::uint64_t key =
        (static_cast<std::uint64_t>(tcw) << 32) | (tsp & 0x3Fu) | (tiled ? 0x40u : 0u);
    if (auto it = entries_.find(key); it != entries_.end()) {
        ++hits;
        return it->second.texture;
    }
    Entry e;
    std::vector<std::uint32_t> pixels;
    if (!describe_texture(tcw, tsp, 0, e.info) ||
        !decode_texture(e.info, vram_, vram_size_, palette_, pixels)) {
        ++failed;
        entries_.emplace(key, e);  // remembered, so a bad texture is not retried every frame
        return 0;
    }
    glGenTextures(1, &e.texture);
    glBindTexture(GL_TEXTURE_2D, e.texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(e.info.width),
                 static_cast<GLsizei>(e.info.height), 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    const GLint filter = tsp_filter_mode(tsp) != 0 ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S,
                    static_cast<GLint>(wrap(tsp_clamp_u(tsp) != 0, tsp_flip_u(tsp) != 0, tiled)));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T,
                    static_cast<GLint>(wrap(tsp_clamp_v(tsp) != 0, tsp_flip_v(tsp) != 0, tiled)));
    ++decoded;
    const unsigned t = e.texture;
    entries_.emplace(key, e);
    return t;
}

// --- the renderer -----------------------------------------------------------------------------

bool Renderer::create(Context& ctx, int) {
    if (!ctx.create()) {
        error_ = ctx.error();
        return false;
    }
    const GLuint vs = compile(GL_VERTEX_SHADER, kVertex, error_);
    const GLuint fs = vs ? compile(GL_FRAGMENT_SHADER, kFragment, error_) : 0;
    if (!vs || !fs)
        return false;
    program_ = glCreateProgram();
    glAttachShader(program_, vs);
    glAttachShader(program_, fs);
    glLinkProgram(program_);
    GLint ok = 0;
    glGetProgramiv(program_, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024]{};
        glGetProgramInfoLog(program_, sizeof log, nullptr, log);
        error_ = std::string("program: ") + log;
        return false;
    }
    u_scale_ = glGetUniformLocation(program_, "u_scale");
    u_offset_ = glGetUniformLocation(program_, "u_offset");
    u_mode_ = glGetUniformLocation(program_, "u_mode");
    u_alpha_ref_ = glGetUniformLocation(program_, "u_alpha_ref");
    u_clip_ = glGetUniformLocation(program_, "u_clip");
    u_clip_mode_ = glGetUniformLocation(program_, "u_clip_mode");
    glUseProgram(program_);
    glUniform1i(glGetUniformLocation(program_, "tex"), 0);
    glUniformBlockBinding(program_, glGetUniformBlockIndex(program_, "Fog"), 0);

    glGenBuffers(1, &fog_ubo_);
    glBindBuffer(GL_UNIFORM_BUFFER, fog_ubo_);
    glBufferData(GL_UNIFORM_BUFFER, sizeof(FogUniform), nullptr, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, fog_ubo_);

    glGenVertexArrays(1, &vao_);
    glBindVertexArray(vao_);
    glGenBuffers(1, &vbo_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    const GLsizei stride = static_cast<GLsizei>(kFloatsPerVertex * sizeof(float));
    const int sizes[4] = {3, 2, 4, 4};
    std::size_t at = 0;
    for (GLuint i = 0; i < 4; ++i) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, sizes[i], GL_FLOAT, GL_FALSE, stride,
                              reinterpret_cast<const void*>(at * sizeof(float)));
        at += static_cast<std::size_t>(sizes[i]);
    }

    // Bound when a polygon's texture cannot be decoded; the shader is told not to sample it.
    const std::uint32_t white = 0xFFFFFFFFu;
    glGenTextures(1, &white_);
    glBindTexture(GL_TEXTURE_2D, white_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &white);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return true;
}

void Renderer::set_memory(const std::uint8_t* vram, std::size_t vram_size,
                          const std::uint32_t* palette_ram, PaletteFormat palette_format) {
    textures_.set_memory(vram, vram_size, palette_ram, palette_format);
}

void Renderer::draw(const Frame& frame, const FrameGeometry& geometry) {
    drawn_polygons = drawn_vertices = textured_polygons = blended_polygons =
        punch_through_polygons = 0;
    if (frame.vertices.empty())
        return;

    // Which textures repeat is the union over every polygon that samples them (see the Vulkan
    // renderer's prepare()).
    std::unordered_map<std::uint64_t, bool> tiled;
    for (const auto& list : frame.lists)
        for (const Polygon& p : list)
            if (pcw_texture(p.pcw)) {
                bool& t = tiled[(static_cast<std::uint64_t>(p.tcw) << 32) | (p.tsp & 0x3Fu)];
                t = t || polygon_tiles(frame, p);
            }

    staging_.resize(frame.vertices.size() * kFloatsPerVertex);
    float* out = staging_.data();
    for (const Vertex& v : frame.vertices) {
        out[0] = v.x;
        out[1] = v.y;
        out[2] = v.z;
        out[3] = v.u;
        out[4] = v.v;
        unpack_colour(v.base, out + 5);
        unpack_colour(v.offset, out + 9);
        out += kFloatsPerVertex;
    }
    glUseProgram(program_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(staging_.size() * sizeof(float)),
                 staging_.data(), GL_STREAM_DRAW);
    const FogUniform fog = fog_uniform(geometry.fog);
    glBindBuffer(GL_UNIFORM_BUFFER, fog_ubo_);
    glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof fog, &fog);

    // The offscreen framebuffer's row 0 is read back first, so guest row 0 goes to GL's y = -1:
    // the Vulkan projection works unchanged and only the winding flips (glFrontFace below).
    glUniform2f(u_scale_, 2.0f / geometry.width, 2.0f / geometry.height);
    glUniform2f(u_offset_, -1.0f - 2.0f * geometry.left / geometry.width,
                -1.0f - 2.0f * geometry.top / geometry.height);
    glUniform1f(u_alpha_ref_, geometry.alpha_ref);
    glFrontFace(GL_CW);
    glEnable(GL_DEPTH_TEST);
    glActiveTexture(GL_TEXTURE0);

    struct Item {
        const Polygon* poly;
        float depth;
        bool blended;
        bool alpha_test;
    };
    std::vector<Item> items;
    const auto add_list = [&](ListType list, bool blended, bool alpha_test) {
        for (const Polygon& p : frame.lists[static_cast<unsigned>(list)]) {
            float nearest = 0.0f;
            for (std::uint32_t i = 0; i < p.count; ++i)
                nearest = std::max(nearest, frame.vertices[p.first + i].z);
            items.push_back({&p, nearest, blended, alpha_test});
        }
    };
    add_list(ListType::Opaque, false, false);
    add_list(ListType::PunchThrough, false, true);
    const std::size_t translucent_start = items.size();
    add_list(ListType::Translucent, true, false);
    std::stable_sort(items.begin() + static_cast<std::ptrdiff_t>(translucent_start), items.end(),
                     [](const Item& a, const Item& b) { return a.depth < b.depth; });

    for (const Item& item : items) {
        const Polygon& p = *item.poly;
        glDepthFunc(depth_compare(isp_depth_mode(p.isp)));
        glDepthMask((item.blended || isp_z_write_disable(p.isp)) ? GL_FALSE : GL_TRUE);
        const std::uint32_t cull = isp_cull_mode(p.isp);
        if (cull >= 2) {
            glEnable(GL_CULL_FACE);
            glCullFace(cull == 2 ? GL_FRONT : GL_BACK);
        } else {
            glDisable(GL_CULL_FACE);
        }
        if (item.blended) {
            glEnable(GL_BLEND);
            glBlendFunc(src_factor(tsp_src_instr(p.tsp)), dst_factor(tsp_dst_instr(p.tsp)));
        } else {
            glDisable(GL_BLEND);
        }
        GLuint texture = 0;
        if (pcw_texture(p.pcw)) {
            const std::uint64_t key = (static_cast<std::uint64_t>(p.tcw) << 32) | (p.tsp & 0x3Fu);
            texture = textures_.get(p.tcw, p.tsp, tiled[key]);
        }
        int mode = 0;
        if (texture) {
            mode = static_cast<int>(tsp_shading_instruction(p.tsp)) | 4;
            if (tsp_ignore_texture_alpha(p.tsp))
                mode |= 8;
            ++textured_polygons;
        }
        glBindTexture(GL_TEXTURE_2D, texture ? texture : white_);
        if (pcw_offset(p.pcw))
            mode |= 16;
        if (item.alpha_test) {
            mode |= 32;
            ++punch_through_polygons;
        }
        if (tsp_use_alpha(p.tsp))
            mode |= 64;
        mode |= static_cast<int>(tsp_fog_control(p.tsp) << 7);
        if (tsp_colour_clamp(p.tsp))
            mode |= 512;
        if (item.blended)
            ++blended_polygons;
        glUniform1i(u_mode_, mode);
        glUniform1i(u_clip_mode_, static_cast<int>(p.tile_clip));
        glUniform4f(u_clip_, p.clip_x0, p.clip_y0, p.clip_x1, p.clip_y1);
        glDrawArrays(GL_TRIANGLE_STRIP, static_cast<GLint>(p.first),
                     static_cast<GLsizei>(p.count));
        ++drawn_polygons;
        drawn_vertices += p.count;
    }
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
}

// --- the offscreen framebuffer ----------------------------------------------------------------

bool Offscreen::create(Context& ctx, std::uint32_t width, std::uint32_t height) {
    if (!ctx.create()) {
        error_ = ctx.error();
        return false;
    }
    width_ = width;
    height_ = height;
    glGenFramebuffers(1, &fbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glGenRenderbuffers(1, &colour_);
    glBindRenderbuffer(GL_RENDERBUFFER, colour_);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, static_cast<GLsizei>(width),
                          static_cast<GLsizei>(height));
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, colour_);
    glGenRenderbuffers(1, &depth_);
    glBindRenderbuffer(GL_RENDERBUFFER, depth_);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT32F, static_cast<GLsizei>(width),
                          static_cast<GLsizei>(height));
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        error_ = "the offscreen framebuffer is incomplete";
        return false;
    }
    pixels_.resize(static_cast<std::size_t>(width) * height);
    return true;
}

bool Offscreen::render(Renderer& renderer, const Frame& frame, const FrameGeometry& geometry) {
    if (!fbo_)
        return false;
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, static_cast<GLsizei>(width_), static_cast<GLsizei>(height_));
    glDepthMask(GL_TRUE);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClearDepthf(0.0f);  // the hardware's depth grows towards the viewer
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    renderer.draw(frame, geometry);
    glReadPixels(0, 0, static_cast<GLsizei>(width_), static_cast<GLsizei>(height_), GL_RGBA,
                 GL_UNSIGNED_BYTE, pixels_.data());
    have_pixels_ = true;
    ++frames;
    return true;
}

}  // namespace dream::render::vk
