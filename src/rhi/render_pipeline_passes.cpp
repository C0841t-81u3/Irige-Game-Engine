#include "rhi/render_pipeline.hpp"

#include <algorithm>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "irige/c_api.h"
#include "runtime/engine_runtime.hpp"

namespace irige::rhi {

namespace {

void extract_frustum_planes(const glm::mat4& vp, float out_planes[24]) noexcept {
    const glm::vec4 row0{vp[0][0], vp[1][0], vp[2][0], vp[3][0]};
    const glm::vec4 row1{vp[0][1], vp[1][1], vp[2][1], vp[3][1]};
    const glm::vec4 row2{vp[0][2], vp[1][2], vp[2][2], vp[3][2]};
    const glm::vec4 row3{vp[0][3], vp[1][3], vp[2][3], vp[3][3]};

    const glm::vec4 raw[6] = {
        row3 + row0,  // Left
        row3 - row0,  // Right
        row3 + row1,  // Bottom
        row3 - row1,  // Top
        row3 + row2,  // Near
        row3 - row2,  // Far
    };

    for (int i = 0; i < 6; ++i) {
        const float len = glm::length(glm::vec3(raw[i]));
        const glm::vec4 norm = (len > 1e-6f) ? (raw[i] / len) : glm::vec4{0.0f, 1.0f, 0.0f, 0.0f};
        out_planes[i * 4 + 0] = norm.x;
        out_planes[i * 4 + 1] = norm.y;
        out_planes[i * 4 + 2] = norm.z;
        out_planes[i * 4 + 3] = norm.w;
    }
}

}  // namespace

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
    frame.view_proj = camera.projection_matrix(aspect) * camera.view_matrix();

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

    std::uint32_t visible_entities = 0u;
    std::uint32_t draw_calls = 0u;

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

    // 1. Directional Shadow Map Pass (texel-snapped orthographic projection)
    if (shadow_pass_.is_valid()) {
        shadow_pass_.resize(static_cast<int>(sun_cfg.shadow_resolution));

        glm::vec3 cam_fwd_xz{camera.forward().x, 0.0f, camera.forward().z};
        if (glm::dot(cam_fwd_xz, cam_fwd_xz) > 1e-4f) {
            cam_fwd_xz = glm::normalize(cam_fwd_xz);
        } else {
            cam_fwd_xz = glm::vec3{0.0f, 0.0f, -1.0f};
        }
        const glm::vec3 shadow_focus = camera.position + cam_fwd_xz * (sun_cfg.shadow_radius * 0.45f);
        frame.light_view_proj = shadow_pass_.compute_light_view_proj(
            frame.sun_dir, shadow_focus, sun_cfg.shadow_radius);
        frame.shadow_map_texture = shadow_pass_.depth_texture();
        frame.shadow_enabled = (sun_active && sun_cfg.cast_shadows) ? 1.0f : 0.0f;
        frame.shadow_bias = sun_cfg.shadow_bias;

        if (sun_active && sun_cfg.cast_shadows) {
            std::span<IrigeInstanceData> shadow_inst_staging;
            std::span<DrawElementsIndirectCommand> shadow_cmds;
            std::array<IrigeDrawBucket, InstancedPass::kMeshBuckets> shadow_buckets{};
            std::uint32_t shadow_vis = 0u;
            GpuCullDispatch shadow_gpu{};

            if (swarm_drawable) {
                float light_planes[24]{};
                extract_frustum_planes(frame.light_view_proj, light_planes);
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
                } else if (!use_gpu_cull) {
                    core::ScopedProfilePass cull_shadow(profiler, core::ProfilePass::CullAndPack);
                    shadow_inst_staging = frame_arena.alloc_array<IrigeInstanceData>(total_entities);
                    shadow_cmds = frame_arena.alloc_array<DrawElementsIndirectCommand>(InstancedPass::kMeshBuckets);
                    if (!shadow_inst_staging.empty() && !shadow_cmds.empty()) {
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
            }

            {
                core::ScopedProfilePass shadow_scope(profiler, core::ProfilePass::ShadowPass);
                shadow_pass_.begin(frame.light_view_proj);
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
                } else if (shadow_vis > 0 && !shadow_inst_staging.empty() && !shadow_cmds.empty()) {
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
                if (char_shadow_count > 0u && !char_cmd_scratch.empty()) {
                    draw_calls += shadow_pass_.draw_instanced_submesh(
                        instanced_pass_,
                        mesh_library_,
                        0u,
                        std::span<const IrigeInstanceData>{char_shadow_instances.data(), char_shadow_count},
                        char_cmd_scratch);
                }
                shadow_pass_.end();
            }
        }
    }

    // 2. Main Camera Frustum Cull & LOD Compaction for Instanced Entities (GPU Compute default / CPU fallback)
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

    // 3. Color PBR Render Pass (offscreen FBO for Editor or direct backbuffer for Standalone)
    {
        core::ScopedProfilePass color_scope(profiler, core::ProfilePass::ColorPass);
        if (to_backbuffer) {
            active_renderer_->begin_backbuffer_pass(safe_w, safe_h);
            active_renderer_->resize(safe_w, safe_h);
            active_renderer_->begin_frame();
        } else {
            viewport_fbo_.bind();
            active_renderer_->resize(safe_w, safe_h);
            active_renderer_->begin_frame();
        }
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
