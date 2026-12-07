#pragma once

#include <cstdint>
#include <glm/glm.hpp>

namespace irige::rhi {

struct FrameUniforms;

/// Cached GL uniform locations shared across terrain, instanced, and mesh PBR programs.
struct PbrFrameUniformLocations {
    int u_view_proj{-1};
    int u_view_matrix{-1};
    int u_light_view_projs{-1};
    int u_cascade_splits{-1};
    int u_shadow_map_array{-1};
    int u_brdf_lut{-1};
    int u_has_brdf_lut{-1};
    int u_camera_pos{-1};
    int u_sun_dir{-1};
    int u_sun_color{-1};
    int u_fog_density{-1};
    int u_sky_turbidity{-1};
    int u_atmosphere_density{-1};
    int u_ibl_intensity{-1};
    int u_shadow_enabled{-1};
    int u_shadow_bias{-1};
    int u_shadow_pcf_radius{-1};
    int u_debug_cascades{-1};
};

/// Queries shared PBR/CSM/Atmosphere/IBL uniform locations on a linked OpenGL program.
[[nodiscard]] PbrFrameUniformLocations query_pbr_frame_uniforms(std::uint32_t program) noexcept;

/// Uploads shared `FrameUniforms` and binds CSM texture unit 3 + BRDF LUT unit 4 via DSA.
void bind_pbr_frame_uniforms(
    std::uint32_t program,
    const PbrFrameUniformLocations& locs,
    const FrameUniforms& frame) noexcept;

/// Extracts 6 normalized inward-facing frustum planes (`[nx, ny, nz, d] * 6`) from `vp`.
void extract_frustum_planes(const glm::mat4& vp, float out_planes[24]) noexcept;

}  // namespace irige::rhi
