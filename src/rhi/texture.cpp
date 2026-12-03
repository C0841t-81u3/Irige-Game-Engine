#include "rhi/texture.hpp"

#include <algorithm>
#include <cmath>

namespace irige::rhi {

Texture2D::~Texture2D() {
    destroy();
}

Texture2D::Texture2D(Texture2D&& other) noexcept
    : handle_(other.handle_),
      width_(other.width_),
      height_(other.height_),
      vram_bytes_(other.vram_bytes_) {
    other.handle_ = 0;
    other.width_ = 0;
    other.height_ = 0;
    other.vram_bytes_ = 0;
}

Texture2D& Texture2D::operator=(Texture2D&& other) noexcept {
    if (this != &other) {
        destroy();
        handle_ = other.handle_;
        width_ = other.width_;
        height_ = other.height_;
        vram_bytes_ = other.vram_bytes_;
        other.handle_ = 0;
        other.width_ = 0;
        other.height_ = 0;
        other.vram_bytes_ = 0;
    }
    return *this;
}

bool Texture2D::create_rgba8(
    int width,
    int height,
    const std::uint8_t* rgba_pixels,
    bool srgb,
    bool generate_mips,
    GLenum wrap_s,
    GLenum wrap_t,
    GLenum min_filter,
    GLenum mag_filter) noexcept {
    if (!rgba_pixels || width <= 0 || height <= 0 ||
        !gl::CreateTextures || !gl::TextureStorage2D || !gl::TextureSubImage2D ||
        !gl::TextureParameteri) {
        return false;
    }

    destroy();

    const int max_dim = std::max(width, height);
    const int levels = generate_mips
        ? (1 + static_cast<int>(std::floor(std::log2(static_cast<double>(max_dim)))))
        : 1;
    const GLenum internal_fmt = srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8;

    gl::CreateTextures(GL_TEXTURE_2D, 1, &handle_);
    gl::TextureStorage2D(handle_, levels, internal_fmt, width, height);
    gl::TextureSubImage2D(handle_, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba_pixels);

    if (levels > 1 && gl::GenerateTextureMipmap) {
        gl::GenerateTextureMipmap(handle_);
    }

    const GLenum effective_min = (levels > 1) ? min_filter : GL_LINEAR;
    gl::TextureParameteri(handle_, GL_TEXTURE_MIN_FILTER, static_cast<GLint>(effective_min));
    gl::TextureParameteri(handle_, GL_TEXTURE_MAG_FILTER, static_cast<GLint>(mag_filter));
    gl::TextureParameteri(handle_, GL_TEXTURE_WRAP_S, static_cast<GLint>(wrap_s));
    gl::TextureParameteri(handle_, GL_TEXTURE_WRAP_T, static_cast<GLint>(wrap_t));

    width_ = width;
    height_ = height;
    const std::size_t base_bytes = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    vram_bytes_ = (levels > 1) ? (base_bytes * 4u / 3u) : base_bytes;
    return true;
}

void Texture2D::destroy() noexcept {
    if (handle_ && gl::DeleteTextures) {
        gl::DeleteTextures(1, &handle_);
        handle_ = 0;
    }
    width_ = 0;
    height_ = 0;
    vram_bytes_ = 0;
}

void Texture2D::bind(std::uint32_t unit) const noexcept {
    if (handle_ && gl::BindTextureUnit) {
        gl::BindTextureUnit(unit, handle_);
    }
}

}  // namespace irige::rhi
