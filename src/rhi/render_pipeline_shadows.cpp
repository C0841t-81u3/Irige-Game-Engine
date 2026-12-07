#include "rhi/render_pipeline.hpp"

#include <algorithm>
#include <array>

#include "irige/c_api.h"
#include "rhi/pbr_uniforms.hpp"
#include "runtime/engine_runtime.hpp"

namespace irige::rhi {

std::uint32_t RenderPipeline::render_shadow_cascades(
    const runtime::EngineRuntime& runtime,
    core::LinearArena& frame_arena,
    core::FrameProfiler* profiler,
    FrameUniforms& frame,
    float aspect,
    bool sun_active,
    bool terrain_active,
    bool swarm_drawable,
    bool use_gpu_cull,
    std::uint32_t total_entities,
    std::uint32_t raw_gpu_count,
    std::span<const IrigeInstanceData> char_shadow_instances,
    std::span<DrawElementsIndirectCommand> char_cmd_scratch) noexcept {
    if (!shadow_pass_.is_valid()) {
        return 0u;
    }

    const auto& scene = runtime.scene();
    const auto& camera = runtime.camera();
    const auto& sun_cfg = scene.sun();
    const auto& swarm_cfg = scene.swarm();
    const IrigeEcsWorld* ecs_world = runtime.ecs_world();

    shadow_pass_.resize(static_cast<int>(sun_cfg.shadow_resolution));

    const float shadow_far = std::clamp(sun_cfg.shadow_radius * 2.1666667f, 60.0f, 650.0f);
    const ShadowPass::CascadeData cascades = shadow_pass_.compute_cascade_splits_and_matrices(
        frame.sun_dir,
        frame.view_matrix,
        camera.fov_deg,
        aspect,
        0.25f,
        shadow_far,
        sun_cfg.csm_lambda);
    shadow_pass_.set_last_cascades(cascades);

    frame.light_view_projs = cascades.light_view_projs;
    frame.cascade_splits = glm::vec3{
        cascades.split_depths[0], cascades.split_depths[1], cascades.split_depths[2]};
    frame.shadow_map_texture = shadow_pass_.depth_texture();
    frame.shadow_enabled = (sun_active && sun_cfg.cast_shadows) ? 1.0f : 0.0f;
    frame.shadow_bias = sun_cfg.shadow_bias;

    if (!sun_active || !sun_cfg.cast_shadows) {
        return 0u;
    }

    std::span<IrigeInstanceData> shadow_inst_staging;
    std::span<DrawElementsIndirectCommand> shadow_cmds;
    if (swarm_drawable && !use_gpu_cull && total_entities > 0u) {
        shadow_inst_staging = frame_arena.alloc_array<IrigeInstanceData>(total_entities);
        shadow_cmds = frame_arena.alloc_array<DrawElementsIndirectCommand>(InstancedPass::kMeshBuckets);
    }

    std::uint32_t draw_calls = 0u;
    for (std::size_t c = 0u; c < ShadowPass::kCascadeCount; ++c) {
        std::array<IrigeDrawBucket, InstancedPass::kMeshBuckets> shadow_buckets{};
        std::uint32_t shadow_vis = 0u;
        GpuCullDispatch shadow_gpu{};

        if (swarm_drawable) {
            float light_planes[24]{};
            extract_frustum_planes(cascades.light_view_projs[c], light_planes);
            if (use_gpu_cull && raw_gpu_count > 0u) {
                core::ScopedProfilePass gpu_shadow(profiler, core::ProfilePass::GpuCull);
                shadow_gpu = gpu_cull_pass_.dispatch(
                    mesh_library_,
                    raw_gpu_count,
                    light_planes,
                    true,
                    frame.camera_pos,
                    swarm_cfg.lod1_distance,
                    swarm_cfg.lod2_distance,
                    false);
            } else if (!use_gpu_cull && !shadow_inst_staging.empty() && !shadow_cmds.empty()) {
                core::ScopedProfilePass cull_shadow(profiler, core::ProfilePass::CullAndPack);
                shadow_vis = irige_ecs_cull_and_pack(
                    ecs_world,
                    light_planes,
                    1u,
                    shadow_inst_staging.data(),
                    static_cast<std::uint32_t>(shadow_inst_staging.size()),
                    shadow_buckets.data(),
                    static_cast<std::uint32_t>(shadow_buckets.size()));
            }
        }

        core::ScopedProfilePass shadow_scope(profiler, core::ProfilePass::ShadowPass);
        shadow_pass_.begin_cascade(c, cascades.light_view_projs[c]);
        if (terrain_active) {
            shadow_pass_.draw_terrain(*active_renderer_, frame.model);
            ++draw_calls;
        }
        if (shadow_gpu.valid) {
            draw_calls += shadow_pass_.draw_instanced_external_indirect(
                instanced_pass_,
                mesh_library_,
                shadow_gpu.out_ssbo,
                shadow_gpu.out_offset,
                shadow_gpu.out_size,
                shadow_gpu.indirect_buf,
                shadow_gpu.indirect_offset,
                GpuCullPass::kBuckets);
        } else if (shadow_vis > 0u && !shadow_inst_staging.empty() && !shadow_cmds.empty()) {
            draw_calls += shadow_pass_.draw_instanced(
                instanced_pass_,
                mesh_library_,
                std::span<const IrigeInstanceData>{shadow_inst_staging.data(), shadow_vis},
                shadow_buckets,
                shadow_cmds);
        }
        for (const auto& node : scene.nodes()) {
            if (!node.active || !node.cast_shadows ||
                (node.type != scene::NodeType::MeshInstance &&
                 node.type != scene::NodeType::CharacterBody3D)) {
                continue;
            }
            if (const assets::GpuMeshModel* model = cached_model(node.model_cache_idx)) {
                const std::span<const glm::mat4> skin_mats = model->is_skinned()
                    ? runtime.node_skin_matrices(node.id)
                    : std::span<const glm::mat4>{};
                draw_calls += shadow_pass_.draw_model(
                    *model,
                    scene.world_matrix(node.id),
                    model->is_skinned() ? &bone_palette_ : nullptr,
                    skin_mats);
            }
        }
        if (!char_shadow_instances.empty() && !char_cmd_scratch.empty()) {
            draw_calls += shadow_pass_.draw_instanced_submesh(
                instanced_pass_,
                mesh_library_,
                0u,
                char_shadow_instances,
                char_cmd_scratch);
        }
    }
    shadow_pass_.end();
    return draw_calls;
}

}  // namespace irige::rhi
