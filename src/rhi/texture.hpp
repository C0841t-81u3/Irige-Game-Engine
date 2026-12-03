#pragma once

#include <cstddef>
#include <cstdint>

#include "rhi/gl_loader.hpp"

namespace irige::rhi {

/// RAII OpenGL 4.5 DSA immutable 2D texture wrapper with mipmap support.
class Texture2D {
public:
    Texture2D() = default;
    ~Texture2D();

    Texture2D(const Texture2D&) = delete;
    Texture2D& operator=(const Texture2D&) = delete;

    Texture2D(Texture2D&& other) noexcept;
    Texture2D& operator=(Texture2D&& other) noexcept;

    /// Allocates immutable GPU storage (`GL_SRGB8_ALPHA8` or `GL_RGBA8`) and uploads RGBA8 pixels.
    bool create_rgba8(
        int width,
        int height,
        const std::uint8_t* rgba_pixels,
        bool srgb,
        bool generate_mips = true,
        GLenum wrap_s = GL_REPEAT,
        GLenum wrap_t = GL_REPEAT,
        GLenum min_filter = GL_LINEAR_MIPMAP_LINEAR,
        GLenum mag_filter = GL_LINEAR) noexcept;

    /// Releases the owned OpenGL texture handle.
    void destroy() noexcept;

    /// Binds this texture to the specified texture image unit via DSA `glBindTextureUnit`.
    void bind(std::uint32_t unit) const noexcept;

    [[nodiscard]] bool is_valid() const noexcept { return handle_ != 0; }
    [[nodiscard]] std::uint32_t handle() const noexcept { return handle_; }
    [[nodiscard]] int width() const noexcept { return width_; }
    [[nodiscard]] int height() const noexcept { return height_; }
    [[nodiscard]] std::size_t vram_bytes() const noexcept { return vram_bytes_; }

private:
    std::uint32_t handle_{0};
    int width_{0};
    int height_{0};
    std::size_t vram_bytes_{0};
};

}  // namespace irige::rhi
