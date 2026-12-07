#pragma once

#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>

namespace irige::rhi {

/// Zero-asset OpenGL 4.5 procedural PBR Image-Based Lighting (IBL) pass.
/// Generates a compact 128x128 `GL_RG16F` Split-Sum GGX BRDF integration LUT once at RHI init
/// for use with analytical procedural sky irradiance & roughness-mipped specular reflections.
class IblPass {
public:
    static constexpr int kBrdfLutSize = 128;
    static constexpr std::uint32_t kBrdfSampleCount = 64u;

    IblPass() = default;
    ~IblPass();

    IblPass(const IblPass&) = delete;
    IblPass& operator=(const IblPass&) = delete;

    bool init();
    void shutdown() noexcept;

    /// Evaluates Karis Split-Sum GGX BRDF integration `(scale, bias)` for `(NdotV, roughness)`.
    [[nodiscard]] static glm::vec2 integrate_brdf(float n_dot_v, float roughness) noexcept;

    [[nodiscard]] bool is_valid() const noexcept { return brdf_lut_tex_ != 0; }
    [[nodiscard]] std::uint32_t brdf_lut_texture() const noexcept { return brdf_lut_tex_; }
    [[nodiscard]] int resolution() const noexcept { return kBrdfLutSize; }
    [[nodiscard]] std::size_t vram_bytes() const noexcept {
        if (brdf_lut_tex_ == 0) {
            return 0u;
        }
        return static_cast<std::size_t>(kBrdfLutSize) * static_cast<std::size_t>(kBrdfLutSize) * 4u;
    }

private:
    std::uint32_t brdf_lut_tex_{0};
};

}  // namespace irige::rhi
