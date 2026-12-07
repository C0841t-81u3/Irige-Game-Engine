#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <glm/glm.hpp>

#include "irige/c_api.h"
#include "rhi/instanced_pass.hpp"
#include "rhi/mesh_library.hpp"
#include "rhi/renderer.hpp"

namespace irige::rhi {

/// Quality-aware distance thresholds for automatic LOD selection (`LOD0 -> LOD1 -> LOD2`).
struct LodDistances {
    float lod1{45.0f};
    float lod2{110.0f};
};

/// Returns quality-scaled LOD thresholds keeping `lod2 >= lod1 + 8.0f` and `lod1 >= 10.0f`.
[[nodiscard]] LodDistances lod_distances_for_preset(
    QualityPreset preset,
    float base_lod1 = 45.0f,
    float base_lod2 = 110.0f) noexcept;

/// Output buffer slice & indirect draw command handle emitted by `GpuCullPass::dispatch`.
struct GpuCullDispatch {
    std::uint32_t out_ssbo{0};
    std::size_t out_offset{0};
    std::size_t out_size{0};
    std::uint32_t indirect_buf{0};
    std::size_t indirect_offset{0};
    std::uint32_t entity_count{0};
    bool valid{false};
};

/// OpenGL 4.5 3-pass compute pipeline for GPU frustum culling, distance-based LOD selection
/// (`LOD0 / LOD1 / LOD2`), exclusive prefix scan, and compacted `glMultiDrawElementsIndirect`
/// generation with zero per-frame allocations and triple-buffered ring storage.
class GpuCullPass {
public:
    static constexpr std::size_t kWorkgroupSize = 64u;
    static constexpr std::size_t kFamilies = MeshLibrary::kMeshFamilies;
    static constexpr std::size_t kLodLevels = MeshLibrary::kLodLevels;
    static constexpr std::size_t kBuckets = MeshLibrary::kTotalSubmeshes;
    static constexpr std::size_t kMaxEntities = IRIGE_ECS_MAX_ENTITIES;
    static constexpr std::size_t kUploadRingFrames = 3u;
    static constexpr std::size_t kDispatchRingSlots = 12u;  // 3 frames * (3 CSM cascades + 1 color pass)

    GpuCullPass() = default;
    ~GpuCullPass();

    GpuCullPass(const GpuCullPass&) = delete;
    GpuCullPass& operator=(const GpuCullPass&) = delete;

    /// Compiles compute shaders and allocates triple-buffered immutable GPU storage.
    bool init(
        const std::string& count_comp_path,
        const std::string& prefix_comp_path,
        const std::string& scatter_comp_path);

    /// Releases all GPU buffers, sync objects, and compute programs.
    void shutdown() noexcept;

    /// Advances the input upload ring frame and collects any non-blocking completed GPU counters.
    void begin_frame() noexcept;

    /// Uploads compact 48-byte raw entity descriptors once per frame into the current upload ring slot.
    void upload_raw_instances(
        const MeshLibrary& meshes,
        std::span<const IrigeGpuRawInstance> raw_instances) noexcept;

    /// Runs Count -> Prefix -> Scatter compute passes for `raw_count` uploaded entities.
    /// Does NOT issue any blocking GPU readback.
    [[nodiscard]] GpuCullDispatch dispatch(
        const MeshLibrary& meshes,
        std::uint32_t raw_count,
        const float* frustum_planes24,
        bool enable_culling,
        const glm::vec3& camera_pos,
        float lod1_distance,
        float lod2_distance,
        bool record_color_stats = false) noexcept;

    /// Polls already-signaled GPU fences (0ns wait) and returns latest completed visible count.
    [[nodiscard]] std::uint32_t poll_visible_entities(std::uint32_t max_entities) noexcept;

    /// Resets cached async visible statistics when entity count is cleared/inactive.
    void reset_stats() noexcept;

    /// Explicit synchronous readback strictly for deterministic unit tests (never called in frame loop).
    bool readback_last_dispatch(
        std::span<DrawElementsIndirectCommand, kBuckets> out_cmds,
        std::span<IrigeInstanceData> out_instances = {},
        std::array<std::uint32_t, kBuckets>* out_bucket_counts = nullptr) const noexcept;

    [[nodiscard]] bool is_valid() const noexcept {
        return count_prog_ != 0 && prefix_prog_ != 0 && scatter_prog_ != 0 &&
               raw_ssbo_ != 0 && vis_ssbo_ != 0 && bucket_state_ssbo_ != 0 &&
               submesh_meta_ssbo_ != 0 && out_ssbo_ != 0 && indirect_buf_ != 0;
    }
    [[nodiscard]] std::size_t vram_bytes() const noexcept { return vram_bytes_; }
    [[nodiscard]] std::array<std::uint32_t, kBuckets> last_color_bucket_counts() const noexcept {
        return last_color_bucket_counts_;
    }

private:
    struct GpuSubMeshMeta {
        std::uint32_t count{0};
        std::uint32_t first_index{0};
        std::int32_t base_vertex{0};
        std::uint32_t pad{0};
    };
    static_assert(sizeof(GpuSubMeshMeta) == 16, "SubMeshMeta must match std430 16-byte stride");

    struct DispatchSlotState {
        void* fence{nullptr};
        bool is_color_pass{false};
        std::uint32_t entity_count{0u};
    };

    void upload_submesh_meta(const MeshLibrary& meshes) noexcept;
    void poll_completed_slot(std::size_t slot_idx, bool block_if_busy) noexcept;
    void delete_slot_fence(std::size_t slot_idx) noexcept;

    std::uint32_t count_prog_{0};
    std::uint32_t prefix_prog_{0};
    std::uint32_t scatter_prog_{0};

    int u_count_entity_count_{-1};
    int u_count_enable_cull_{-1};
    int u_count_camera_pos_{-1};
    int u_count_lod1_dist_{-1};
    int u_count_lod2_dist_{-1};
    int u_count_frustum_planes_{-1};
    int u_scatter_entity_count_{-1};
    int u_scatter_max_output_{-1};

    std::uint32_t raw_ssbo_{0};
    std::uint32_t vis_ssbo_{0};
    std::uint32_t bucket_state_ssbo_{0};
    std::uint32_t submesh_meta_ssbo_{0};
    std::uint32_t out_ssbo_{0};
    std::uint32_t indirect_buf_{0};

    std::size_t ssbo_align_{256u};
    std::size_t raw_frame_stride_{0};
    std::size_t vis_slot_stride_{0};
    std::size_t bucket_slot_stride_{0};
    std::size_t out_slot_stride_{0};
    std::size_t indirect_slot_stride_{0};
    std::size_t vram_bytes_{0};

    std::size_t upload_frame_{0};
    std::size_t dispatch_slot_{0};
    std::size_t last_dispatched_slot_{0};
    std::uint32_t uploaded_raw_count_{0};
    std::uint32_t uploaded_mesh_vao_{0};

    std::array<DispatchSlotState, kDispatchRingSlots> slots_{};
    std::array<std::uint32_t, kBuckets> last_color_bucket_counts_{};
    std::uint32_t last_color_visible_{0u};
    bool has_color_visible_{false};
};

}  // namespace irige::rhi
