#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <glm/glm.hpp>

#include "assets/gltf_importer.hpp"
#include "rhi/bone_palette_buffer.hpp"
#include "rhi/renderer.hpp"
#include "rhi/texture.hpp"

namespace irige::rhi {

/// OpenGL 4.5 PBR mesh pass supporting both static and 4-bone GPU-skinned glTF meshes,
/// mipmapped PBR textures, 1x1 fallbacks, and 3x3 PCF directional shadows.
class MeshPass {
public:
    MeshPass() = default;
    ~MeshPass();

    MeshPass(const MeshPass&) = delete;
    MeshPass& operator=(const MeshPass&) = delete;

    bool init(const std::string& vert_shader_path, const std::string& frag_shader_path);
    bool init(
        const std::string& static_vert_path,
        const std::string& skinned_vert_path,
        const std::string& frag_path);
    void shutdown() noexcept;

    /// Draws all primitives of `model` with zero heap allocations. Returns draw call count.
    std::uint32_t draw_model(
        const FrameUniforms& frame,
        const assets::GpuMeshModel& model,
        const glm::mat4& model_matrix,
        const glm::vec3& albedo_tint,
        float metallic_scale,
        float roughness_scale,
        BonePaletteBuffer* bone_palette = nullptr,
        std::span<const glm::mat4> skin_matrices = {}) const noexcept;

    [[nodiscard]] bool is_valid() const noexcept {
        return static_prog_.handle != 0 && default_white_.is_valid() &&
               default_normal_.is_valid() && default_mr_.is_valid();
    }
    [[nodiscard]] bool has_skinning() const noexcept {
        return skinned_prog_.handle != 0 && fallback_bones_.is_valid();
    }
    [[nodiscard]] std::size_t vram_bytes() const noexcept {
        return default_white_.vram_bytes() + default_normal_.vram_bytes() +
               default_mr_.vram_bytes() + fallback_bones_.vram_bytes();
    }

private:
    struct ProgramState {
        std::uint32_t handle{0};
        int u_view_proj{-1};
        int u_model{-1};
        int u_normal_matrix{-1};
        int u_light_view_proj{-1};
        int u_albedo_map{-1};
        int u_normal_map{-1};
        int u_mr_map{-1};
        int u_shadow_map{-1};
        int u_camera_pos{-1};
        int u_sun_dir{-1};
        int u_sun_color{-1};
        int u_fog_density{-1};
        int u_shadow_enabled{-1};
        int u_shadow_bias{-1};
        int u_albedo_tint{-1};
        int u_metallic_factor{-1};
        int u_roughness_factor{-1};
    };

    static void query_uniforms(ProgramState& prog) noexcept;
    static void bind_frame_uniforms(
        const ProgramState& prog,
        const FrameUniforms& frame,
        const glm::mat4& model_matrix,
        const glm::mat3& normal_mat) noexcept;

    ProgramState static_prog_{};
    ProgramState skinned_prog_{};
    mutable BonePaletteBuffer fallback_bones_{};

    Texture2D default_white_{};
    Texture2D default_normal_{};
    Texture2D default_mr_{};
};

}  // namespace irige::rhi
