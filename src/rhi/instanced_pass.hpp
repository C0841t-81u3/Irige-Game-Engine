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

/// Pre-allocated triple-buffered OpenGL 4.5 DSA ring SSBO + ring Indirect Command Buffer pass
/// rendering up to 16,384 entities across all megabuffer meshes in a single `glMultiDrawElementsIndirect` call
/// without overwriting in-flight GPU ranges across Shadow & Color passes or across 3 frames in flight.
class InstancedPass {
public:
    static constexpr std::size_t kMaxInstances = IRIGE_ECS_MAX_ENTITIES;
    static constexpr std::size_t kMeshBuckets = IRIGE_ECS_MESH_COUNT;
    static constexpr std::size_t kTotalBuckets = MeshLibrary::kTotalSubmeshes;
    static constexpr std::size_t kRingFrames = 3u;
    static constexpr std::size_t kMaxBatchesPerFrame = 8u;
    static constexpr std::size_t kMaxFrameInstances = kMaxInstances * 2u + 512u;
    static constexpr std::size_t kMaxFrameCommands = kTotalBuckets * kMaxBatchesPerFrame;

    InstancedPass() = default;
    ~InstancedPass();

    InstancedPass(const InstancedPass&) = delete;
    InstancedPass& operator=(const InstancedPass&) = delete;

    /// Compiles instanced PBR shaders and allocates immutable triple-buffered GPU ring SSBO + indirect buffers.
    bool init(const std::string& vert_shader_path, const std::string& frag_shader_path);

    /// Releases GPU program, SSBO, and indirect command buffer.
    void shutdown() noexcept;

    /// Advances the triple-buffered ring slice for a new frame (zero-stall across Shadow/Color passes).
    void begin_frame() noexcept;

    /// Appends visible packed instances and indirect commands to the next aligned ring slot without
    /// overwriting any earlier batch in the same frame, returning active command count.
    std::size_t upload_batch(
        const MeshLibrary& meshes,
        std::span<const IrigeInstanceData> visible_instances,
        std::span<const IrigeDrawBucket> buckets,
        std::span<DrawElementsIndirectCommand> cmd_scratch) noexcept;

    /// Binds the active ring SSBO sub-range via `glBindBufferRange` and issues 1 `glMultiDrawElementsIndirect`
    /// call at the active indirect command offset using the already-bound shader program.
    void dispatch_indirect(const MeshLibrary& meshes, std::size_t active_cmds) const noexcept;

    /// Binds caller-supplied GPU SSBO + indirect command buffer (e.g. `GpuCullPass`) and issues 1
    /// `glMultiDrawElementsIndirect` call using the already-bound shader program.
    void dispatch_external_indirect(
        const MeshLibrary& meshes,
        std::uint32_t ssbo_buf,
        std::size_t ssbo_offset,
        std::size_t ssbo_size,
        std::uint32_t indirect_buf,
        std::size_t indirect_offset,
        std::size_t cmd_count) const noexcept;

    /// Uploads only the visible packed instances into the next ring slot and issues 1 `glMultiDrawElementsIndirect` call.
    /// Returns the number of draw calls submitted (0 if no visible instances, 1 otherwise).
    std::uint32_t render(
        const FrameUniforms& frame,
        const MeshLibrary& meshes,
        std::span<const IrigeInstanceData> visible_instances,
        std::span<const IrigeDrawBucket> buckets,
        std::span<DrawElementsIndirectCommand> cmd_scratch) noexcept;

    /// Renders pre-culled GPU SSBO + GPU-generated indirect draw commands in 1 `glMultiDrawElementsIndirect` call.
    std::uint32_t render_external_indirect(
        const FrameUniforms& frame,
        const MeshLibrary& meshes,
        std::uint32_t ssbo_buf,
        std::size_t ssbo_offset,
        std::size_t ssbo_size,
        std::uint32_t indirect_buf,
        std::size_t indirect_offset,
        std::size_t cmd_count) noexcept;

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
    [[nodiscard]] std::size_t ring_frame() const noexcept { return ring_frame_; }
    [[nodiscard]] std::size_t ssbo_offset_alignment() const noexcept { return ssbo_offset_align_; }
    [[nodiscard]] std::size_t ssbo_frame_stride() const noexcept { return ssbo_frame_stride_; }
    [[nodiscard]] std::size_t current_ssbo_offset() const noexcept { return active_ssbo_offset_; }
    [[nodiscard]] std::size_t current_ssbo_size() const noexcept { return active_ssbo_size_; }
    [[nodiscard]] std::size_t current_indirect_offset() const noexcept { return active_indirect_offset_; }

private:
    void bind_frame_uniforms(const FrameUniforms& frame) const noexcept;

    std::uint32_t program_{0};
    std::uint32_t ssbo_{0};
    std::uint32_t indirect_buf_{0};
    std::size_t vram_bytes_{0};

    // Triple-buffered ring allocation state
    std::size_t ssbo_offset_align_{256u};
    std::size_t ssbo_frame_stride_{0};
    std::size_t indirect_frame_stride_{0};
    std::size_t ring_frame_{0};
    std::size_t ssbo_cursor_{0};
    std::size_t ssbo_frame_end_{0};
    std::size_t indirect_cursor_{0};
    std::size_t indirect_frame_end_{0};
    std::size_t active_ssbo_offset_{0};
    std::size_t active_ssbo_size_{0};
    std::size_t active_indirect_offset_{0};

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
