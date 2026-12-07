#pragma once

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

/// OpenGL 4.5 DSA directional depth shadow map pass (`1024 / 2048 / 4096`) with texel-snapped
/// orthographic light projection and unified rendering across terrain, ECS entities, and glTF meshes.
class ShadowPass {
public:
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

    void begin(const glm::mat4& light_view_proj) noexcept;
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
        return fbo_ != 0 && depth_texture_ != 0 &&
               terrain_prog_ != 0 && instanced_prog_ != 0 && mesh_prog_ != 0;
    }
    [[nodiscard]] std::uint32_t depth_texture() const noexcept { return depth_texture_; }
    [[nodiscard]] int resolution() const noexcept { return resolution_; }
    [[nodiscard]] std::size_t vram_bytes() const noexcept {
        if (depth_texture_ == 0 || resolution_ <= 0) {
            return 0;
        }
        return static_cast<std::size_t>(resolution_) * static_cast<std::size_t>(resolution_) * 4u;
    }

private:
    bool create_framebuffer(int resolution) noexcept;
    void destroy_framebuffer() noexcept;

    std::uint32_t fbo_{0};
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
};

}  // namespace irige::rhi
