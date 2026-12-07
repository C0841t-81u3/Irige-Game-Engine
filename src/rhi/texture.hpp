#pragma once

#include <cstddef>
#include <cstdint>

#include "rhi/gl_loader.hpp"
#include "rhi/renderer.hpp"

namespace irige::rhi {

/// Hardware-supported GPU block compression format selected at RHI initialization.
enum class TextureCompressionFormat : std::uint8_t {
    Uncompressed = 0,
    DXT5_S3TC,
    BC7_BPTC,
};

/// Probed OpenGL 4.5 GPU texture compression capabilities.
struct TextureCompressionCaps {
    bool bptc_supported{false};
    bool s3tc_supported{false};
    bool s3tc_srgb_supported{false};
    TextureCompressionFormat preferred{TextureCompressionFormat::Uncompressed};
};

/// Mipmap bias & decode-resolution quality tier controlling VRAM budget.
enum class TextureQuality : std::uint8_t {
    Low = 0,
    Medium,
    High,
    Ultra,
};

/// Runtime GPU texture compression and mipmap VRAM budget settings.
struct TextureBudgetConfig {
    bool enable_compression{true};
    TextureQuality quality{TextureQuality::Medium};
    std::uint32_t vram_budget_mb{512u};
};

/// Probes GPU texture compression extensions (`GL_ARB_texture_compression_bptc`, `GL_EXT_texture_compression_s3tc`)
/// on the active OpenGL 4.5 Core context using `glGetIntegerv(GL_NUM_EXTENSIONS)` and `glGetStringi`.
[[nodiscard]] TextureCompressionCaps probe_texture_compression_caps() noexcept;

[[nodiscard]] const char* texture_compression_format_name(TextureCompressionFormat fmt) noexcept;
[[nodiscard]] const char* texture_quality_name(TextureQuality quality) noexcept;
[[nodiscard]] int mip_bias_for_quality(TextureQuality quality) noexcept;
[[nodiscard]] int max_texture_dimension_for_quality(TextureQuality quality) noexcept;
[[nodiscard]] std::uint32_t vram_budget_mb_for_quality(TextureQuality quality) noexcept;
[[nodiscard]] TextureBudgetConfig make_texture_budget_for_preset(
    QualityPreset preset,
    bool enable_compression = true) noexcept;
[[nodiscard]] int shadow_resolution_for_preset(QualityPreset preset) noexcept;
[[nodiscard]] int shadow_pcf_radius_for_preset(QualityPreset preset) noexcept;

/// RAII OpenGL 4.5 DSA immutable 2D texture wrapper with GPU block compression,
/// mipmap bias streaming controls, and exact driver-backed VRAM reporting.
class Texture2D {
public:
    Texture2D() = default;
    ~Texture2D();

    Texture2D(const Texture2D&) = delete;
    Texture2D& operator=(const Texture2D&) = delete;

    Texture2D(Texture2D&& other) noexcept;
    Texture2D& operator=(Texture2D&& other) noexcept;

    /// Allocates immutable GPU storage (compressed BC7/DXT5 when enabled & supported, or `GL_SRGB8_ALPHA8` / `GL_RGBA8`)
    /// and uploads RGBA8 pixels with optional mipmaps and mip-level bias.
    bool create_rgba8(
        int width,
        int height,
        const std::uint8_t* rgba_pixels,
        bool srgb,
        bool generate_mips = true,
        GLenum wrap_s = GL_REPEAT,
        GLenum wrap_t = GL_REPEAT,
        GLenum min_filter = GL_LINEAR_MIPMAP_LINEAR,
        GLenum mag_filter = GL_LINEAR,
        const TextureBudgetConfig* budget = nullptr,
        const TextureCompressionCaps* caps = nullptr) noexcept;

    /// Updates `GL_TEXTURE_BASE_LEVEL` and `GL_TEXTURE_MAX_LEVEL` live without reloading from disk.
    void apply_mip_bias(int mip_bias) noexcept;

    /// Releases the owned OpenGL texture handle.
    void destroy() noexcept;

    /// Binds this texture to the specified texture image unit via DSA `glBindTextureUnit`.
    void bind(std::uint32_t unit) const noexcept;

    [[nodiscard]] bool is_valid() const noexcept { return handle_ != 0; }
    [[nodiscard]] std::uint32_t handle() const noexcept { return handle_; }
    [[nodiscard]] int width() const noexcept { return width_; }
    [[nodiscard]] int height() const noexcept { return height_; }
    [[nodiscard]] int mip_levels() const noexcept { return mip_levels_; }
    [[nodiscard]] int base_level() const noexcept { return base_level_; }
    [[nodiscard]] GLenum internal_format() const noexcept { return internal_format_; }
    [[nodiscard]] TextureCompressionFormat compression_format() const noexcept { return compression_format_; }
    [[nodiscard]] bool is_compressed() const noexcept {
        return compression_format_ != TextureCompressionFormat::Uncompressed;
    }
    [[nodiscard]] bool is_srgb() const noexcept { return srgb_; }
    [[nodiscard]] std::size_t vram_bytes() const noexcept { return vram_bytes_; }

private:
    std::uint32_t handle_{0};
    int width_{0};
    int height_{0};
    int mip_levels_{0};
    int base_level_{0};
    GLenum internal_format_{GL_RGBA8};
    TextureCompressionFormat compression_format_{TextureCompressionFormat::Uncompressed};
    bool srgb_{false};
    std::size_t vram_bytes_{0};
};

}  // namespace irige::rhi
