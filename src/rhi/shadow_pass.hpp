#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <glm/glm.hpp>

#include "assets/gltf_importer.hpp"
#include "irige/c_api.h"
#include "rhi/bone_palette_buffer.hpp"
#include "rhi/instanced_pass.hpp"
#include "rhi/mesh_library.hpp"
#include "rhi/renderer.hpp"

namespace irige::rhi {

struct ShadowShaderPaths {
    std::string terrain_vert;
    std::string terrain_frag;
    std::string instanced_vert;
    std::string instanced_frag;
    std::string mesh_vert;
    std::string mesh_frag;
    std::string skinned_mesh_vert{};
};

/// OpenGL 4.5 DSA 3-cascade directional depth shadow map pass (`GL_TEXTURE_2D_ARRAY`, `1024/2048/4096`)
/// with practical logarithmic/linear frustum splits, texel-snapped orthographic projections,
/// and unified shadow rendering across terrain, ECS entities, and glTF meshes.
class ShadowPass {
public:
    static constexpr std::size_t kCascadeCount = 3u;

    struct CascadeData {
        std::array<glm::mat4, kCascadeCount> light_view_projs{
            glm::mat4{1.0f}, glm::mat4{1.0f}, glm::mat4{1.0f}};
        std::array<float, kCascadeCount> split_depths{22.0f, 85.0f, 260.0f};
        std::array<float, kCascadeCount> ortho_radii{20.0f, 65.0f, 180.0f};
        std::array<glm::vec3, kCascadeCount> focus_centers{};
    };

    ShadowPass() = default;
    ~ShadowPass();

    ShadowPass(const ShadowPass&) = delete;
    ShadowPass& operator=(const ShadowPass&) = delete;

    bool init(const ShadowShaderPaths& paths, int resolution = 2048);
    bool resize(int resolution) noexcept;
    void shutdown() noexcept;

    /// Computes a texel-snapped orthographic `uLightViewProj` aligned to `sun_dir` and centered at `focus_center`.
    [[nodiscard]] glm::mat4 compute_light_view_proj(
        const glm::vec3& sun_dir,
        const glm::vec3& focus_center,
        float ortho_radius) const noexcept;

    /// Computes 3 practical logarithmic/linear frustum splits and texel-snapped cascade matrices
    /// from the active camera view/projection parameters.
    [[nodiscard]] CascadeData compute_cascade_splits_and_matrices(
        const glm::vec3& sun_dir,
        const glm::mat4& camera_view,
        float fov_deg,
        float aspect_ratio,
        float near_plane,
        float far_plane,
        float lambda = 0.65f) const noexcept;

    void set_last_cascades(const CascadeData& cascades) noexcept { last_cascades_ = cascades; }
    [[nodiscard]] const CascadeData& last_cascades() const noexcept { return last_cascades_; }

    void begin_cascade(std::size_t cascade_idx, const glm::mat4& light_view_proj) noexcept;
    void begin(const glm::mat4& light_view_proj) noexcept { begin_cascade(0u, light_view_proj); }

    void draw_terrain(IRenderer& renderer, const glm::mat4& model_matrix) const noexcept;
    std::uint32_t draw_instanced(
        InstancedPass& instanced_pass,
        const MeshLibrary& meshes,
        std::span<const IrigeInstanceData> shadow_instances,
        std::span<const IrigeDrawBucket> buckets,
        std::span<DrawElementsIndirectCommand> cmd_scratch) const noexcept;
    std::uint32_t draw_instanced_external_indirect(
        InstancedPass& instanced_pass,
        const MeshLibrary& meshes,
        std::uint32_t ssbo_buf,
        std::size_t ssbo_offset,
        std::size_t ssbo_size,
        std::uint32_t indirect_buf,
        std::size_t indirect_offset,
        std::size_t cmd_count) const noexcept;
    std::uint32_t draw_instanced_submesh(
        InstancedPass& instanced_pass,
        const MeshLibrary& meshes,
        std::uint32_t submesh_idx,
        std::span<const IrigeInstanceData> instances,
        std::span<DrawElementsIndirectCommand> cmd_scratch) const noexcept;
    std::uint32_t draw_model(
        const assets::GpuMeshModel& model,
        const glm::mat4& model_matrix,
        BonePaletteBuffer* bone_palette = nullptr,
        std::span<const glm::mat4> skin_matrices = {}) const noexcept;
    void end() noexcept;

    [[nodiscard]] bool is_valid() const noexcept {
        return cascade_fbos_[0] != 0 && cascade_fbos_[1] != 0 && cascade_fbos_[2] != 0 &&
               depth_texture_ != 0 &&
               terrain_prog_ != 0 && instanced_prog_ != 0 && mesh_prog_ != 0;
    }
    [[nodiscard]] std::uint32_t depth_texture() const noexcept { return depth_texture_; }
    [[nodiscard]] int resolution() const noexcept { return resolution_; }
    [[nodiscard]] std::size_t cascade_count() const noexcept { return kCascadeCount; }
    [[nodiscard]] std::size_t vram_bytes() const noexcept {
        if (depth_texture_ == 0 || resolution_ <= 0) {
            return 0;
        }
        return static_cast<std::size_t>(resolution_) * static_cast<std::size_t>(resolution_) *
               4u * kCascadeCount;
    }

private:
    bool create_framebuffer(int resolution) noexcept;
    void destroy_framebuffer() noexcept;

    std::array<std::uint32_t, kCascadeCount> cascade_fbos_{};
    std::uint32_t depth_texture_{0};
    int resolution_{2048};

    std::uint32_t terrain_prog_{0};
    int u_terrain_lvp_{-1};
    int u_terrain_model_{-1};

    std::uint32_t instanced_prog_{0};
    int u_instanced_lvp_{-1};

    std::uint32_t mesh_prog_{0};
    int u_mesh_lvp_{-1};
    int u_mesh_model_{-1};

    std::uint32_t skinned_mesh_prog_{0};
    int u_skinned_lvp_{-1};
    int u_skinned_model_{-1};
    mutable BonePaletteBuffer fallback_bones_{};

    glm::mat4 current_lvp_{1.0f};
    CascadeData last_cascades_{};
};

}  // namespace irige::rhi
