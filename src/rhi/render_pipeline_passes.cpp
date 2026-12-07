#include "rhi/render_pipeline.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "irige/c_api.h"
#include "rhi/pbr_uniforms.hpp"
#include "runtime/engine_runtime.hpp"

namespace irige::rhi {

RenderStats RenderPipeline::render_frame(
    const runtime::EngineRuntime& runtime,
    core::LinearArena& frame_arena,
    core::FrameProfiler* profiler) noexcept {
    return render_to_target(
        runtime,
        frame_arena,
        profiler,
        false,
        viewport_fbo_.width(),
        viewport_fbo_.height());
}

RenderStats RenderPipeline::render_backbuffer(
    const runtime::EngineRuntime& runtime,
    core::LinearArena& frame_arena,
    int width,
    int height,
    core::FrameProfiler* profiler) noexcept {
    return render_to_target(runtime, frame_arena, profiler, true, width, height);
}

RenderStats RenderPipeline::render_to_target(
    const runtime::EngineRuntime& runtime,
    core::LinearArena& frame_arena,
    core::FrameProfiler* profiler,
    bool to_backbuffer,
    int target_w,
    int target_h) noexcept {
    RenderStats stats{};
    if (!active_renderer_) {
        last_stats_ = stats;
        return stats;
    }

    const int safe_w = std::max(1, target_w);
    const int safe_h = std::max(1, target_h);

    const auto& scene = runtime.scene();
    const auto& camera = runtime.camera();
    const IrigeEcsWorld* ecs_world = runtime.ecs_world();

    instanced_pass_.begin_frame();
    bone_palette_.begin_frame();

    auto frame_slot = frame_arena.alloc_array<FrameUniforms>(1);
    if (frame_slot.empty()) {
        last_stats_ = stats;
        return stats;
    }

    auto& frame = frame_slot[0];
    const float aspect = static_cast<float>(safe_w) / static_cast<float>(safe_h);
    frame.view_matrix = camera.view_matrix();
    frame.view_proj = camera.projection_matrix(aspect) * frame.view_matrix;
    frame.inv_view_proj = glm::inverse(frame.view_proj);

    const scene::SceneNode* terrain_node = scene.find_node(scene.terrain_node_id());
    const bool terrain_active = !terrain_node || terrain_node->active;
    frame.model = terrain_active ? scene.world_matrix(scene.terrain_node_id()) : glm::mat4(1.0f);
    frame.camera_pos = camera.position;

    const auto& sun_cfg = scene.sun();
    frame.sun_dir = sun_cfg.direction();
    const scene::SceneNode* sun_node = scene.find_node(scene.sun_node_id());
    const bool sun_active = !sun_node || sun_node->active;
    frame.sun_color = sun_active ? sun_cfg.hdr_radiance() : glm::vec3(0.0f);
    frame.fog_density = sun_cfg.fog_density;
    frame.sky_turbidity = sun_cfg.sky_turbidity;
    frame.atmosphere_density = sun_cfg.atmosphere_density;
    frame.ibl_intensity = sun_cfg.ibl_intensity;
    frame.brdf_lut_texture = ibl_pass_.is_valid() ? ibl_pass_.brdf_lut_texture() : 0u;
    frame.shadow_pcf_radius = shadow_pcf_radius_;
    frame.debug_cascades = sun_cfg.debug_cascades ? 1.0f : 0.0f;

    const scene::SceneNode* swarm_node = scene.find_node(scene.swarm_node_id());
    const bool swarm_active = !swarm_node || swarm_node->active;
    const auto& swarm_cfg = scene.swarm();
    const std::uint32_t total_entities = ecs_world ? irige_ecs_count(ecs_world) : 0u;
    const bool swarm_drawable = swarm_active && total_entities > 0u &&
                                instanced_pass_.is_valid() && mesh_library_.is_valid();
    const bool use_gpu_cull = swarm_drawable && swarm_cfg.use_gpu_culling && gpu_cull_pass_.is_valid();

    std::uint32_t raw_gpu_count = 0u;
    if (!swarm_drawable) {
        gpu_cull_pass_.reset_stats();
        last_gpu_cull_entities_ = 0u;
    } else if (total_entities != last_gpu_cull_entities_) {
        gpu_cull_pass_.reset_stats();
        last_gpu_cull_entities_ = total_entities;
    }

    if (use_gpu_cull) {
        gpu_cull_pass_.begin_frame();
        core::ScopedProfilePass gpu_upload_scope(profiler, core::ProfilePass::GpuCull);
        auto raw_staging = frame_arena.alloc_array<IrigeGpuRawInstance>(total_entities);
        if (!raw_staging.empty()) {
            raw_gpu_count = irige_ecs_pack_raw_instances(ecs_world, raw_staging.data(), total_entities);
            if (raw_gpu_count > 0u) {
                gpu_cull_pass_.upload_raw_instances(
                    mesh_library_,
                    std::span<const IrigeGpuRawInstance>{raw_staging.data(), raw_gpu_count});
            }
        }
    }

    // Pack active fallback CharacterBody3D capsules (when no glTF model is assigned)
    std::span<IrigeInstanceData> char_color_instances;
    std::span<IrigeInstanceData> char_shadow_instances;
    std::span<DrawElementsIndirectCommand> char_cmd_scratch;
    std::size_t char_color_count = 0u;
    std::size_t char_shadow_count = 0u;

    if (instanced_pass_.is_valid() && mesh_library_.is_valid()) {
        std::size_t max_chars = 0u;
        for (const auto& node : scene.nodes()) {
            if (node.active && node.type == scene::NodeType::CharacterBody3D &&
                !cached_model(node.model_cache_idx)) {
                ++max_chars;
            }
        }
        if (max_chars > 0u) {
            char_color_instances = frame_arena.alloc_array<IrigeInstanceData>(max_chars);
            char_shadow_instances = frame_arena.alloc_array<IrigeInstanceData>(max_chars);
            char_cmd_scratch = frame_arena.alloc_array<DrawElementsIndirectCommand>(InstancedPass::kMeshBuckets);
            for (const auto& node : scene.nodes()) {
                if (!node.active || node.type != scene::NodeType::CharacterBody3D ||
                    cached_model(node.model_cache_idx)) {
                    continue;
                }
                const float rad_scale = std::max(node.character.capsule_radius, 0.1f) / 0.46f;
                const float h_scale = std::max(node.character.capsule_height, 0.4f) * 0.5f;
                const glm::mat4 inst_mat = glm::scale(
                    scene.world_matrix(node.id),
                    glm::vec3{rad_scale, h_scale, rad_scale});

                IrigeInstanceData payload{};
                std::memcpy(payload.model, glm::value_ptr(inst_mat), sizeof(payload.model));
                payload.color_roughness[0] = node.albedo_tint.r;
                payload.color_roughness[1] = node.albedo_tint.g;
                payload.color_roughness[2] = node.albedo_tint.b;
                payload.color_roughness[3] = std::clamp(node.roughness_scale, 0.05f, 1.0f);

                if (char_color_count < char_color_instances.size()) {
                    char_color_instances[char_color_count++] = payload;
                }
                if (node.cast_shadows && char_shadow_count < char_shadow_instances.size()) {
                    char_shadow_instances[char_shadow_count++] = payload;
                }
            }
        }
    }

    // 1. 3-Cascade Directional Shadow Map Pass (texel-snapped practical splits)
    std::uint32_t draw_calls = render_shadow_cascades(
        runtime,
        frame_arena,
        profiler,
        frame,
        aspect,
        sun_active,
        terrain_active,
        swarm_drawable,
        use_gpu_cull,
        total_entities,
        raw_gpu_count,
        std::span<const IrigeInstanceData>{char_shadow_instances.data(), char_shadow_count},
        char_cmd_scratch);

    // 2. Main Camera Frustum Cull & LOD Compaction for Instanced Entities
    std::uint32_t visible_entities = 0u;
    std::span<IrigeInstanceData> inst_staging;
    std::span<DrawElementsIndirectCommand> cmd_staging;
    std::array<IrigeDrawBucket, InstancedPass::kMeshBuckets> buckets{};
    GpuCullDispatch color_gpu{};

    if (swarm_drawable) {
        float frustum_planes[24]{};
        extract_frustum_planes(frame.view_proj, frustum_planes);
        if (use_gpu_cull && raw_gpu_count > 0u) {
            core::ScopedProfilePass gpu_color(profiler, core::ProfilePass::GpuCull);
            color_gpu = gpu_cull_pass_.dispatch(
                mesh_library_,
                raw_gpu_count,
                frustum_planes,
                swarm_cfg.frustum_culling,
                frame.camera_pos,
                swarm_cfg.lod1_distance,
                swarm_cfg.lod2_distance,
                true);
            visible_entities = swarm_cfg.frustum_culling
                ? gpu_cull_pass_.poll_visible_entities(raw_gpu_count)
                : raw_gpu_count;
        } else if (!use_gpu_cull) {
            core::ScopedProfilePass cull_color(profiler, core::ProfilePass::CullAndPack);
            inst_staging = frame_arena.alloc_array<IrigeInstanceData>(total_entities);
            cmd_staging = frame_arena.alloc_array<DrawElementsIndirectCommand>(InstancedPass::kMeshBuckets);
            if (!inst_staging.empty() && !cmd_staging.empty()) {
                visible_entities = irige_ecs_cull_and_pack(
                    ecs_world,
                    frustum_planes,
                    swarm_cfg.frustum_culling ? 1u : 0u,
                    inst_staging.data(),
                    static_cast<std::uint32_t>(inst_staging.size()),
                    buckets.data(),
                    static_cast<std::uint32_t>(buckets.size()));
            }
        }
    }

    // 3. Color PBR + Procedural Sky Dome Render Pass
    {
        core::ScopedProfilePass color_scope(profiler, core::ProfilePass::ColorPass);
        if (to_backbuffer) {
            active_renderer_->begin_backbuffer_pass(safe_w, safe_h);
        } else {
            viewport_fbo_.bind();
        }
        active_renderer_->resize(safe_w, safe_h);
        active_renderer_->begin_frame();

        if (terrain_active) {
            active_renderer_->draw_terrain(frame);
            ++draw_calls;
        }
        if (color_gpu.valid) {
            draw_calls += instanced_pass_.render_external_indirect(
                frame,
                mesh_library_,
                color_gpu.out_ssbo,
                color_gpu.out_offset,
                color_gpu.out_size,
                color_gpu.indirect_buf,
                color_gpu.indirect_offset,
                GpuCullPass::kBuckets);
        } else if (visible_entities > 0 && !inst_staging.empty() && !cmd_staging.empty()) {
            draw_calls += instanced_pass_.render(
                frame,
                mesh_library_,
                std::span<const IrigeInstanceData>{inst_staging.data(), visible_entities},
                buckets,
                cmd_staging);
        }
        if (mesh_pass_.is_valid()) {
            for (const auto& node : scene.nodes()) {
                if (!node.active ||
                    (node.type != scene::NodeType::MeshInstance &&
                     node.type != scene::NodeType::CharacterBody3D)) {
                    continue;
                }
                if (const assets::GpuMeshModel* model = cached_model(node.model_cache_idx)) {
                    const std::span<const glm::mat4> skin_mats = model->is_skinned()
                        ? runtime.node_skin_matrices(node.id)
                        : std::span<const glm::mat4>{};
                    draw_calls += mesh_pass_.draw_model(
                        frame,
                        *model,
                        scene.world_matrix(node.id),
                        node.albedo_tint,
                        node.metallic_scale,
                        node.roughness_scale,
                        model->is_skinned() ? &bone_palette_ : nullptr,
                        skin_mats);
                }
            }
        }
        if (char_color_count > 0u && !char_cmd_scratch.empty()) {
            draw_calls += instanced_pass_.render_submesh(
                frame,
                mesh_library_,
                0u,
                std::span<const IrigeInstanceData>{char_color_instances.data(), char_color_count},
                char_cmd_scratch);
        }
        if (sky_pass_.is_valid()) {
            sky_pass_.draw(frame);
            if (wireframe_) {
                active_renderer_->set_wireframe(true);
            }
            ++draw_calls;
        }
        if (!to_backbuffer) {
            viewport_fbo_.unbind();
        }
    }

    stats.draw_calls = draw_calls;
    stats.visible_entities = visible_entities;
    stats.total_entities = total_entities;
    last_stats_ = stats;
    return stats;
}

}  // namespace irige::rhi
