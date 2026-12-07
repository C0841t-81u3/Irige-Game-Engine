#include "rhi/texture.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace irige::rhi {

namespace {

std::size_t compute_uncompressed_mip_bytes(int width, int height, int levels) noexcept {
    std::size_t total = 0u;
    int w = std::max(1, width);
    int h = std::max(1, height);
    for (int lvl = 0; lvl < levels; ++lvl) {
        total += static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u;
        w = std::max(1, w / 2);
        h = std::max(1, h / 2);
    }
    return total;
}

std::size_t query_compressed_mip_bytes(GLuint handle, int levels, bool& out_compressed) noexcept {
    out_compressed = false;
    if (!handle || levels <= 0 || !gl::GetTextureLevelParameteriv) {
        return 0u;
    }

    GLint is_comp = 0;
    gl::GetTextureLevelParameteriv(handle, 0, GL_TEXTURE_COMPRESSED, &is_comp);
    if (is_comp == 0) {
        return 0u;
    }

    std::size_t total = 0u;
    for (int lvl = 0; lvl < levels; ++lvl) {
        GLint lvl_bytes = 0;
        gl::GetTextureLevelParameteriv(handle, lvl, GL_TEXTURE_COMPRESSED_IMAGE_SIZE, &lvl_bytes);
        if (lvl_bytes <= 0) {
            return 0u;
        }
        total += static_cast<std::size_t>(lvl_bytes);
    }
    out_compressed = true;
    return total;
}

bool upload_immutable_2d(
    GLenum internal_fmt,
    int width,
    int height,
    int levels,
    const std::uint8_t* rgba_pixels,
    bool check_gl_errors,
    GLuint& out_handle) noexcept {
    out_handle = 0u;
    if (check_gl_errors && gl::GetError) {
        while (gl::GetError() != GL_NO_ERROR) {}
    }

    GLuint tex = 0u;
    gl::CreateTextures(GL_TEXTURE_2D, 1, &tex);
    if (!tex) {
        return false;
    }

    gl::TextureStorage2D(tex, levels, internal_fmt, width, height);
    if (check_gl_errors && gl::GetError && gl::GetError() != GL_NO_ERROR) {
        gl::DeleteTextures(1, &tex);
        return false;
    }

    gl::TextureSubImage2D(tex, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba_pixels);
    if (check_gl_errors && gl::GetError && gl::GetError() != GL_NO_ERROR) {
        gl::DeleteTextures(1, &tex);
        return false;
    }

    if (levels > 1 && gl::GenerateTextureMipmap) {
        gl::GenerateTextureMipmap(tex);
        if (check_gl_errors && gl::GetError && gl::GetError() != GL_NO_ERROR) {
            gl::DeleteTextures(1, &tex);
            return false;
        }
    }

    out_handle = tex;
    return true;
}

}  // namespace

TextureCompressionCaps probe_texture_compression_caps() noexcept {
    TextureCompressionCaps caps{};
    if (!gl::GetIntegerv || !gl::GetStringi) {
        return caps;
    }

    GLint num_exts = 0;
    gl::GetIntegerv(GL_NUM_EXTENSIONS, &num_exts);
    if (num_exts <= 0) {
        return caps;
    }

    bool has_srgb_ext = false;
    bool has_s3tc_srgb_ext = false;
    for (GLint i = 0; i < num_exts; ++i) {
        const unsigned char* raw = gl::GetStringi(GL_EXTENSIONS, static_cast<GLuint>(i));
        if (!raw) {
            continue;
        }
        const std::string_view ext(reinterpret_cast<const char*>(raw));
        if (ext == "GL_ARB_texture_compression_bptc" || ext == "GL_EXT_texture_compression_bptc") {
            caps.bptc_supported = true;
        } else if (ext == "GL_EXT_texture_compression_s3tc") {
            caps.s3tc_supported = true;
        } else if (ext == "GL_EXT_texture_sRGB") {
            has_srgb_ext = true;
        } else if (ext == "GL_EXT_texture_compression_s3tc_srgb") {
            has_s3tc_srgb_ext = true;
        }
    }
    caps.s3tc_srgb_supported = caps.s3tc_supported && (has_srgb_ext || has_s3tc_srgb_ext);

    if (caps.bptc_supported) {
        caps.preferred = TextureCompressionFormat::BC7_BPTC;
    } else if (caps.s3tc_supported) {
        caps.preferred = TextureCompressionFormat::DXT5_S3TC;
    } else {
        caps.preferred = TextureCompressionFormat::Uncompressed;
    }
    return caps;
}

const char* texture_compression_format_name(TextureCompressionFormat fmt) noexcept {
    switch (fmt) {
        case TextureCompressionFormat::Uncompressed: return "Uncompressed";
        case TextureCompressionFormat::DXT5_S3TC:    return "DXT5";
        case TextureCompressionFormat::BC7_BPTC:     return "BC7";
    }
    return "Uncompressed";
}

const char* texture_quality_name(TextureQuality quality) noexcept {
    switch (quality) {
        case TextureQuality::Low:    return "Low";
        case TextureQuality::Medium: return "Medium";
        case TextureQuality::High:   return "High";
        case TextureQuality::Ultra:  return "Ultra";
    }
    return "Medium";
}

int mip_bias_for_quality(TextureQuality quality) noexcept {
    switch (quality) {
        case TextureQuality::Low:    return 2;
        case TextureQuality::Medium: return 1;
        case TextureQuality::High:   return 0;
        case TextureQuality::Ultra:  return 0;
    }
    return 1;
}

int max_texture_dimension_for_quality(TextureQuality quality) noexcept {
    switch (quality) {
        case TextureQuality::Low:    return 512;
        case TextureQuality::Medium: return 1024;
        case TextureQuality::High:   return 2048;
        case TextureQuality::Ultra:  return 4096;
    }
    return 1024;
}

std::uint32_t vram_budget_mb_for_quality(TextureQuality quality) noexcept {
    switch (quality) {
        case TextureQuality::Low:    return 256u;
        case TextureQuality::Medium: return 512u;
        case TextureQuality::High:   return 1024u;
        case TextureQuality::Ultra:  return 2048u;
    }
    return 512u;
}

TextureBudgetConfig make_texture_budget_for_preset(QualityPreset preset, bool enable_compression) noexcept {
    TextureBudgetConfig cfg{};
    cfg.enable_compression = enable_compression;
    switch (preset) {
        case QualityPreset::Low:    cfg.quality = TextureQuality::Low; break;
        case QualityPreset::Medium: cfg.quality = TextureQuality::Medium; break;
        case QualityPreset::High:   cfg.quality = TextureQuality::High; break;
        case QualityPreset::Ultra:  cfg.quality = TextureQuality::Ultra; break;
    }
    cfg.vram_budget_mb = vram_budget_mb_for_quality(cfg.quality);
    return cfg;
}

int shadow_resolution_for_preset(QualityPreset preset) noexcept {
    switch (preset) {
        case QualityPreset::Low:    return 1024;
        case QualityPreset::Medium: return 2048;
        case QualityPreset::High:   return 2048;
        case QualityPreset::Ultra:  return 4096;
    }
    return 2048;
}

int shadow_pcf_radius_for_preset(QualityPreset preset) noexcept {
    switch (preset) {
        case QualityPreset::Low:    return 0;  // 1-tap hardware bilinear PCF
        case QualityPreset::Medium: return 1;  // 3x3 PCF
        case QualityPreset::High:   return 1;  // 3x3 PCF
        case QualityPreset::Ultra:  return 2;  // 5x5 PCF
    }
    return 1;
}

Texture2D::~Texture2D() {
    destroy();
}

Texture2D::Texture2D(Texture2D&& other) noexcept
    : handle_(other.handle_),
      width_(other.width_),
      height_(other.height_),
      mip_levels_(other.mip_levels_),
      base_level_(other.base_level_),
      internal_format_(other.internal_format_),
      compression_format_(other.compression_format_),
      srgb_(other.srgb_),
      vram_bytes_(other.vram_bytes_) {
    other.handle_ = 0;
    other.width_ = 0;
    other.height_ = 0;
    other.mip_levels_ = 0;
    other.base_level_ = 0;
    other.internal_format_ = GL_RGBA8;
    other.compression_format_ = TextureCompressionFormat::Uncompressed;
    other.srgb_ = false;
    other.vram_bytes_ = 0;
}

Texture2D& Texture2D::operator=(Texture2D&& other) noexcept {
    if (this != &other) {
        destroy();
        handle_ = other.handle_;
        width_ = other.width_;
        height_ = other.height_;
        mip_levels_ = other.mip_levels_;
        base_level_ = other.base_level_;
        internal_format_ = other.internal_format_;
        compression_format_ = other.compression_format_;
        srgb_ = other.srgb_;
        vram_bytes_ = other.vram_bytes_;

        other.handle_ = 0;
        other.width_ = 0;
        other.height_ = 0;
        other.mip_levels_ = 0;
        other.base_level_ = 0;
        other.internal_format_ = GL_RGBA8;
        other.compression_format_ = TextureCompressionFormat::Uncompressed;
        other.srgb_ = false;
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
    GLenum mag_filter,
    const TextureBudgetConfig* budget,
    const TextureCompressionCaps* caps) noexcept {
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

    const GLenum uncompressed_fmt = srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8;
    GLenum target_fmt = uncompressed_fmt;
    TextureCompressionFormat target_comp = TextureCompressionFormat::Uncompressed;

    const bool can_compress =
        budget != nullptr &&
        budget->enable_compression &&
        caps != nullptr &&
        width >= 4 &&
        height >= 4;

    if (can_compress) {
        if (caps->preferred == TextureCompressionFormat::BC7_BPTC && caps->bptc_supported) {
            target_fmt = srgb ? GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM : GL_COMPRESSED_RGBA_BPTC_UNORM;
            target_comp = TextureCompressionFormat::BC7_BPTC;
        } else if (caps->s3tc_supported && (!srgb || caps->s3tc_srgb_supported)) {
            target_fmt = srgb ? GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT : GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
            target_comp = TextureCompressionFormat::DXT5_S3TC;
        }
    }

    GLenum actual_fmt = target_fmt;
    TextureCompressionFormat actual_comp = target_comp;
    if (actual_comp != TextureCompressionFormat::Uncompressed) {
        if (!upload_immutable_2d(actual_fmt, width, height, levels, rgba_pixels, true, handle_)) {
            // Fallback to DXT5 if BC7 upload failed, then uncompressed RGBA8
            if (actual_comp == TextureCompressionFormat::BC7_BPTC &&
                caps->s3tc_supported &&
                (!srgb || caps->s3tc_srgb_supported)) {
                const GLenum dxt5_fmt = srgb
                    ? GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT
                    : GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
                if (upload_immutable_2d(dxt5_fmt, width, height, levels, rgba_pixels, true, handle_)) {
                    actual_fmt = dxt5_fmt;
                    actual_comp = TextureCompressionFormat::DXT5_S3TC;
                }
            }
            if (!handle_) {
                actual_fmt = uncompressed_fmt;
                actual_comp = TextureCompressionFormat::Uncompressed;
                if (!upload_immutable_2d(actual_fmt, width, height, levels, rgba_pixels, false, handle_)) {
                    return false;
                }
            }
        }
    } else {
        if (!upload_immutable_2d(actual_fmt, width, height, levels, rgba_pixels, false, handle_)) {
            return false;
        }
    }

    const GLenum effective_min = (levels > 1) ? min_filter : GL_LINEAR;
    gl::TextureParameteri(handle_, GL_TEXTURE_MIN_FILTER, static_cast<GLint>(effective_min));
    gl::TextureParameteri(handle_, GL_TEXTURE_MAG_FILTER, static_cast<GLint>(mag_filter));
    gl::TextureParameteri(handle_, GL_TEXTURE_WRAP_S, static_cast<GLint>(wrap_s));
    gl::TextureParameteri(handle_, GL_TEXTURE_WRAP_T, static_cast<GLint>(wrap_t));

    width_ = width;
    height_ = height;
    mip_levels_ = levels;
    internal_format_ = actual_fmt;
    srgb_ = srgb;

    if (actual_comp != TextureCompressionFormat::Uncompressed) {
        bool driver_compressed = false;
        const std::size_t comp_bytes = query_compressed_mip_bytes(handle_, levels, driver_compressed);
        if (driver_compressed && comp_bytes > 0u) {
            compression_format_ = actual_comp;
            vram_bytes_ = comp_bytes;
        } else {
            compression_format_ = TextureCompressionFormat::Uncompressed;
            vram_bytes_ = compute_uncompressed_mip_bytes(width, height, levels);
        }
    } else {
        compression_format_ = TextureCompressionFormat::Uncompressed;
        vram_bytes_ = compute_uncompressed_mip_bytes(width, height, levels);
    }

    const int initial_bias = budget ? mip_bias_for_quality(budget->quality) : 0;
    apply_mip_bias(initial_bias);
    return true;
}

void Texture2D::apply_mip_bias(int mip_bias) noexcept {
    if (!handle_ || !gl::TextureParameteri) {
        base_level_ = 0;
        return;
    }
    const int max_lvl = std::max(0, mip_levels_ - 1);
    const int clamped = std::clamp(mip_bias, 0, max_lvl);
    gl::TextureParameteri(handle_, GL_TEXTURE_BASE_LEVEL, clamped);
    gl::TextureParameteri(handle_, GL_TEXTURE_MAX_LEVEL, max_lvl);
    base_level_ = clamped;
}

void Texture2D::destroy() noexcept {
    if (handle_ && gl::DeleteTextures) {
        gl::DeleteTextures(1, &handle_);
        handle_ = 0;
    }
    width_ = 0;
    height_ = 0;
    mip_levels_ = 0;
    base_level_ = 0;
    internal_format_ = GL_RGBA8;
    compression_format_ = TextureCompressionFormat::Uncompressed;
    srgb_ = false;
    vram_bytes_ = 0;
}

void Texture2D::bind(std::uint32_t unit) const noexcept {
    if (handle_ && gl::BindTextureUnit) {
        gl::BindTextureUnit(unit, handle_);
    }
}

}  // namespace irige::rhi
