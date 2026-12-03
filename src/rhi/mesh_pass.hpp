#pragma once

#include <cstdint>
#include <string>
#include <glm/glm.hpp>

#include "assets/gltf_importer.hpp"
#include "rhi/renderer.hpp"
#include "rhi/texture.hpp"

namespace irige::rhi {

/// OpenGL 4.5 PBR static mesh pass supporting mipmapped glTF albedo/normal/metallic-roughness
/// textures, 1x1 fallback textures, and 3x3 PCF directional shadows.
class MeshPass {
public:
    MeshPass() = default;
    ~MeshPass();

    MeshPass(const MeshPass&) = delete;
    MeshPass& operator=(const MeshPass&) = delete;

    bool init(const std::string& vert_shader_path, const std::string& frag_shader_path);
    void shutdown() noexcept;

    /// Draws all primitives of `model` with zero heap allocations. Returns draw call count.
    std::uint32_t draw_model(
        const FrameUniforms& frame,
        const assets::GpuMeshModel& model,
        const glm::mat4& model_matrix,
        const glm::vec3& albedo_tint,
        float metallic_scale,
        float roughness_scale) const noexcept;

    [[nodiscard]] bool is_valid() const noexcept {
        return program_ != 0 && default_white_.is_valid() &&
               default_normal_.is_valid() && default_mr_.is_valid();
    }

private:
    std::uint32_t program_{0};
    Texture2D default_white_{};
    Texture2D default_normal_{};
    Texture2D default_mr_{};

    int u_view_proj_{-1};
    int u_model_{-1};
    int u_normal_matrix_{-1};
    int u_light_view_proj_{-1};
    int u_albedo_map_{-1};
    int u_normal_map_{-1};
    int u_mr_map_{-1};
    int u_shadow_map_{-1};
    int u_camera_pos_{-1};
    int u_sun_dir_{-1};
    int u_sun_color_{-1};
    int u_fog_density_{-1};
    int u_shadow_enabled_{-1};
    int u_shadow_bias_{-1};
    int u_albedo_tint_{-1};
    int u_metallic_factor_{-1};
    int u_roughness_factor_{-1};
};

}  // namespace irige::rhi
