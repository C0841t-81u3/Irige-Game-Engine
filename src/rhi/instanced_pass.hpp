#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include "irige/c_api.h"
#include "rhi/mesh_library.hpp"
#include "rhi/renderer.hpp"

namespace irige::rhi {

/// OpenGL 4.5 indirect draw payload matching `DrawElementsIndirectCommand` (20 bytes).
struct DrawElementsIndirectCommand {
    std::uint32_t count{0};
    std::uint32_t instance_count{0};
    std::uint32_t first_index{0};
    std::int32_t base_vertex{0};
    std::uint32_t base_instance{0};
};

static_assert(sizeof(DrawElementsIndirectCommand) == 20, "DrawElementsIndirectCommand must be 20 bytes");
static_assert(sizeof(IrigeInstanceData) == 80, "IrigeInstanceData must match GLSL std430 layout (80 bytes)");

/// Pre-allocated OpenGL 4.5 DSA SSBO + Indirect Command Buffer pass rendering up to
/// 16,384 entities across all megabuffer meshes in a single `glMultiDrawElementsIndirect` call.
class InstancedPass {
public:
    static constexpr std::size_t kMaxInstances = IRIGE_ECS_MAX_ENTITIES;
    static constexpr std::size_t kMeshBuckets = IRIGE_ECS_MESH_COUNT;

    InstancedPass() = default;
    ~InstancedPass();

    InstancedPass(const InstancedPass&) = delete;
    InstancedPass& operator=(const InstancedPass&) = delete;

    /// Compiles instanced PBR shaders and allocates immutable-size GPU SSBO + indirect buffers.
    bool init(const std::string& vert_shader_path, const std::string& frag_shader_path);

    /// Releases GPU program, SSBO, and indirect command buffer.
    void shutdown() noexcept;

    /// Uploads only the visible packed instances and active indirect commands, returning active command count.
    std::size_t upload_batch(
        const MeshLibrary& meshes,
        std::span<const IrigeInstanceData> visible_instances,
        std::span<const IrigeDrawBucket> buckets,
        std::span<DrawElementsIndirectCommand> cmd_scratch) noexcept;

    /// Issues 1 `glMultiDrawElementsIndirect` call using the currently uploaded SSBO + indirect buffer
    /// and an already-bound shader program (used by both color and shadow depth passes).
    void dispatch_indirect(const MeshLibrary& meshes, std::size_t active_cmds) const noexcept;

    /// Uploads only the visible packed instances and issues 1 `glMultiDrawElementsIndirect` call.
    /// Returns the number of draw calls submitted (0 if no visible instances, 1 otherwise).
    std::uint32_t render(
        const FrameUniforms& frame,
        const MeshLibrary& meshes,
        std::span<const IrigeInstanceData> visible_instances,
        std::span<const IrigeDrawBucket> buckets,
        std::span<DrawElementsIndirectCommand> cmd_scratch) noexcept;

    /// Convenience helper rendering instances targeting a single procedural megabuffer submesh
    /// (used e.g. for `CharacterBody3D` capsules with zero extra shaders or heap allocations).
    std::uint32_t render_submesh(
        const FrameUniforms& frame,
        const MeshLibrary& meshes,
        std::uint32_t submesh_idx,
        std::span<const IrigeInstanceData> instances,
        std::span<DrawElementsIndirectCommand> cmd_scratch) noexcept;

    [[nodiscard]] bool is_valid() const noexcept {
        return program_ != 0 && ssbo_ != 0 && indirect_buf_ != 0;
    }
    [[nodiscard]] std::size_t vram_bytes() const noexcept { return vram_bytes_; }

private:
    std::uint32_t program_{0};
    std::uint32_t ssbo_{0};
    std::uint32_t indirect_buf_{0};
    std::size_t vram_bytes_{0};

    int u_view_proj_{-1};
    int u_light_view_proj_{-1};
    int u_shadow_map_{-1};
    int u_camera_pos_{-1};
    int u_sun_dir_{-1};
    int u_sun_color_{-1};
    int u_fog_density_{-1};
    int u_shadow_enabled_{-1};
    int u_shadow_bias_{-1};
};

}  // namespace irige::rhi
