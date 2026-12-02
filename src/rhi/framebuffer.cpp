#include "rhi/framebuffer.hpp"

#include <algorithm>
#include <iostream>

#include "rhi/gl_loader.hpp"

namespace irige::rhi {

Framebuffer::~Framebuffer() {
    destroy();
}

Framebuffer::Framebuffer(Framebuffer&& other) noexcept
    : fbo_(other.fbo_),
      color_texture_(other.color_texture_),
      display_texture_(other.display_texture_),
      depth_rbo_(other.depth_rbo_),
      width_(other.width_),
      height_(other.height_) {
    other.fbo_ = 0;
    other.color_texture_ = 0;
    other.display_texture_ = 0;
    other.depth_rbo_ = 0;
    other.width_ = 0;
    other.height_ = 0;
}

Framebuffer& Framebuffer::operator=(Framebuffer&& other) noexcept {
    if (this != &other) {
        destroy();
        fbo_ = other.fbo_;
        color_texture_ = other.color_texture_;
        display_texture_ = other.display_texture_;
        depth_rbo_ = other.depth_rbo_;
        width_ = other.width_;
        height_ = other.height_;
        other.fbo_ = 0;
        other.color_texture_ = 0;
        other.display_texture_ = 0;
        other.depth_rbo_ = 0;
        other.width_ = 0;
        other.height_ = 0;
    }
    return *this;
}

bool Framebuffer::create(int width, int height) noexcept {
    if (!gl::CreateFramebuffers || !gl::CreateTextures || !gl::CreateRenderbuffers ||
        !gl::GenTextures || !gl::TextureView || !gl::TextureStorage2D ||
        !gl::TextureParameteri || !gl::NamedRenderbufferStorage ||
        !gl::NamedFramebufferTexture || !gl::NamedFramebufferRenderbuffer ||
        !gl::CheckNamedFramebufferStatus) {
        return false;
    }

    const int safe_w = std::max(width, 1);
    const int safe_h = std::max(height, 1);

    destroy();

    // Immutable sRGB color storage via OpenGL 4.5 DSA
    gl::CreateTextures(GL_TEXTURE_2D, 1, &color_texture_);
    gl::TextureStorage2D(color_texture_, 1, GL_SRGB8_ALPHA8, safe_w, safe_h);
    gl::TextureParameteri(color_texture_, GL_TEXTURE_MIN_FILTER, static_cast<GLint>(GL_LINEAR));
    gl::TextureParameteri(color_texture_, GL_TEXTURE_MAG_FILTER, static_cast<GLint>(GL_LINEAR));
    gl::TextureParameteri(color_texture_, GL_TEXTURE_WRAP_S, static_cast<GLint>(GL_CLAMP_TO_EDGE));
    gl::TextureParameteri(color_texture_, GL_TEXTURE_WRAP_T, static_cast<GLint>(GL_CLAMP_TO_EDGE));

    // Non-sRGB RGBA8 view sharing the exact same GPU memory so ImGui displays already-sRGB pixels unmodified
    gl::GenTextures(1, &display_texture_);
    gl::TextureView(display_texture_, GL_TEXTURE_2D, color_texture_, GL_RGBA8, 0, 1, 0, 1);
    gl::TextureParameteri(display_texture_, GL_TEXTURE_MIN_FILTER, static_cast<GLint>(GL_LINEAR));
    gl::TextureParameteri(display_texture_, GL_TEXTURE_MAG_FILTER, static_cast<GLint>(GL_LINEAR));
    gl::TextureParameteri(display_texture_, GL_TEXTURE_WRAP_S, static_cast<GLint>(GL_CLAMP_TO_EDGE));
    gl::TextureParameteri(display_texture_, GL_TEXTURE_WRAP_T, static_cast<GLint>(GL_CLAMP_TO_EDGE));

    // Depth-stencil renderbuffer via DSA
    gl::CreateRenderbuffers(1, &depth_rbo_);
    gl::NamedRenderbufferStorage(depth_rbo_, GL_DEPTH24_STENCIL8, safe_w, safe_h);

    // Framebuffer object assembly via DSA
    gl::CreateFramebuffers(1, &fbo_);
    gl::NamedFramebufferTexture(fbo_, GL_COLOR_ATTACHMENT0, color_texture_, 0);
    gl::NamedFramebufferRenderbuffer(fbo_, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth_rbo_);

    const GLenum status = gl::CheckNamedFramebufferStatus(fbo_, GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        std::cerr << "[RHI/GL] Offscreen framebuffer incomplete: 0x" << std::hex << status << std::dec << "\n";
        destroy();
        return false;
    }

    width_ = safe_w;
    height_ = safe_h;
    return true;
}

bool Framebuffer::resize(int width, int height) noexcept {
    const int safe_w = std::max(width, 1);
    const int safe_h = std::max(height, 1);
    if (is_valid() && safe_w == width_ && safe_h == height_) {
        return true;
    }
    return create(safe_w, safe_h);
}

void Framebuffer::destroy() noexcept {
    if (fbo_ && gl::DeleteFramebuffers) {
        gl::DeleteFramebuffers(1, &fbo_);
        fbo_ = 0;
    }
    if (display_texture_ && gl::DeleteTextures) {
        gl::DeleteTextures(1, &display_texture_);
        display_texture_ = 0;
    }
    if (color_texture_ && gl::DeleteTextures) {
        gl::DeleteTextures(1, &color_texture_);
        color_texture_ = 0;
    }
    if (depth_rbo_ && gl::DeleteRenderbuffers) {
        gl::DeleteRenderbuffers(1, &depth_rbo_);
        depth_rbo_ = 0;
    }
    width_ = 0;
    height_ = 0;
}

void Framebuffer::bind() const noexcept {
    if (!is_valid()) {
        return;
    }
    gl::BindFramebuffer(GL_FRAMEBUFFER, fbo_);
    gl::Viewport(0, 0, width_, height_);
    gl::Enable(GL_FRAMEBUFFER_SRGB);
}

void Framebuffer::unbind() const noexcept {
    if (!gl::BindFramebuffer) {
        return;
    }
    gl::Disable(GL_FRAMEBUFFER_SRGB);
    gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
}

}  // namespace irige::rhi
