#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <glm/glm.hpp>

#include "rhi/renderer.hpp"

namespace irige::rhi {

/// Lightweight OpenGL 4.5 procedural Rayleigh/Mie atmospheric sky dome pass.
/// Rendered as a far-plane (`z = 1.0`) fullscreen triangle with `GL_LEQUAL` depth testing after
/// opaque geometry so covered foreground pixels are rejected via early-Z.
class SkyPass {
public:
    SkyPass() = default;
    ~SkyPass();

    SkyPass(const SkyPass&) = delete;
    SkyPass& operator=(const SkyPass&) = delete;

    bool init(const std::string& vert_shader_path, const std::string& frag_shader_path);
    void shutdown() noexcept;

    /// Renders the atmospheric sky dome into the currently bound color/depth framebuffer.
    void draw(const FrameUniforms& frame) const noexcept;

    /// Evaluates linear-space horizon fog radiance matching the GPU atmospheric scattering model.
    [[nodiscard]] static glm::vec3 compute_horizon_fog_color(
        const glm::vec3& view_dir,
        const glm::vec3& sun_dir,
        const glm::vec3& sun_color,
        float turbidity,
        float atmosphere_density) noexcept;

    [[nodiscard]] bool is_valid() const noexcept { return program_ != 0 && empty_vao_ != 0; }
    [[nodiscard]] std::size_t vram_bytes() const noexcept { return 0u; }

private:
    std::uint32_t program_{0};
    std::uint32_t empty_vao_{0};

    int u_inv_view_proj_{-1};
    int u_camera_pos_{-1};
    int u_sun_dir_{-1};
    int u_sun_color_{-1};
    int u_sky_turbidity_{-1};
    int u_atmosphere_density_{-1};
    int u_fog_density_{-1};
};

}  // namespace irige::rhi
