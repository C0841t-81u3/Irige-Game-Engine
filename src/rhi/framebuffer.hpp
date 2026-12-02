#pragma once

#include <cstddef>
#include <cstdint>

namespace irige::rhi {

/// OpenGL 4.5 DSA offscreen framebuffer object (sRGB color texture + RGBA8 display view + depth-stencil RBO).
/// Resizes cleanly on viewport changes with zero per-frame overhead when dimensions stay constant.
class Framebuffer {
public:
    Framebuffer() = default;
    ~Framebuffer();

    Framebuffer(const Framebuffer&) = delete;
    Framebuffer& operator=(const Framebuffer&) = delete;

    Framebuffer(Framebuffer&& other) noexcept;
    Framebuffer& operator=(Framebuffer&& other) noexcept;

    /// Allocates GPU color texture and depth renderbuffer for the given dimensions (clamped >= 1x1).
    bool create(int width, int height) noexcept;

    /// Recreates GPU attachments only when dimensions actually differ from the current size.
    bool resize(int width, int height) noexcept;

    /// Releases all owned OpenGL framebuffer, texture, and renderbuffer objects.
    void destroy() noexcept;

    /// Binds this FBO for rendering, updates the GL viewport, and enables hardware sRGB encoding.
    void bind() const noexcept;

    /// Unbinds back to the default backbuffer and disables sRGB framebuffer encoding for UI passes.
    void unbind() const noexcept;

    [[nodiscard]] std::uint32_t handle() const noexcept { return fbo_; }
    [[nodiscard]] std::uint32_t color_texture() const noexcept { return color_texture_; }
    [[nodiscard]] std::uint32_t display_texture() const noexcept { return display_texture_; }
    [[nodiscard]] std::uint32_t depth_renderbuffer() const noexcept { return depth_rbo_; }
    [[nodiscard]] int width() const noexcept { return width_; }
    [[nodiscard]] int height() const noexcept { return height_; }
    [[nodiscard]] bool is_valid() const noexcept {
        return fbo_ != 0 && color_texture_ != 0 && display_texture_ != 0 && depth_rbo_ != 0;
    }

    /// Estimated VRAM footprint in bytes (RGBA8/SRGB8 color + Depth24/Stencil8 renderbuffer).
    [[nodiscard]] std::size_t vram_bytes() const noexcept {
        if (!is_valid()) {
            return 0;
        }
        return static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_) * 8u;
    }

private:
    std::uint32_t fbo_{0};
    std::uint32_t color_texture_{0};
    std::uint32_t display_texture_{0};
    std::uint32_t depth_rbo_{0};
    int width_{0};
    int height_{0};
};

}  // namespace irige::rhi
