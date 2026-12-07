#include "editor/panels/inspector_panel_internal.hpp"

#include <algorithm>
#include <cfloat>
#include <cstdint>
#include <imgui.h>
#include <glm/glm.hpp>

#include "editor/theme.hpp"
#include "irige/c_api.h"

namespace irige::editor {

void InspectorPanel::draw_camera_section(EditorContext& ctx) {
    if (!ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    auto& cam = ctx.runtime->camera();
    bool cont_changed = false;
    cont_changed |= ImGui::SliderFloat("FOV (deg)", &cam.fov_deg, 25.0f, 90.0f, "%.1f");
    cont_changed |= ImGui::SliderFloat("Fly Speed", &cam.move_speed, 5.0f, 120.0f, "%.1f");
    if (cont_changed) {
        ctx.mark_scene_dirty();
        ctx.mark_continuous_edit("Edit Camera");
    }
    if (ImGui::Checkbox("Clamp Above Terrain", &cam.clamp_to_terrain)) {
        ctx.mark_scene_dirty();
        ctx.record_undo("Edit Camera");
    }
}

void InspectorPanel::draw_sun_section(EditorContext& ctx, scene::SceneNode& node) {
    auto& scene = ctx.runtime->scene();
    if (ImGui::CollapsingHeader("Sun & Atmosphere", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto& sun = scene.sun();
        bool sun_changed = false;
        float azimuth_deg = glm::degrees(sun.azimuth_rad);
        if (ImGui::SliderFloat("Sun Azimuth", &azimuth_deg, 0.0f, 360.0f, "%.1f deg")) {
            sun.azimuth_rad = glm::radians(azimuth_deg);
            node.transform.rotation_deg.y = azimuth_deg;
            sun_changed = true;
        }
        if (ImGui::SliderFloat("Sun Elevation", &sun.elevation_deg, 2.0f, 88.0f, "%.1f deg")) {
            node.transform.rotation_deg.x = -sun.elevation_deg;
            sun_changed = true;
        }
        sun_changed |= ImGui::SliderFloat("Sun Intensity", &sun.intensity, 0.0f, 10.0f, "%.2f");
        sun_changed |= ImGui::ColorEdit3("Sun Color", &sun.color.x);
        sun_changed |= ImGui::SliderFloat("Fog Density", &sun.fog_density, 0.0f, 0.02f, "%.5f");
        if (sun_changed) {
            ctx.mark_scene_dirty();
            ctx.mark_continuous_edit("Edit SunLight");
        }
    }

    if (ImGui::CollapsingHeader("Sky & IBL", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto& sun = scene.sun();
        bool sky_changed = false;
        sky_changed |= ImGui::SliderFloat("Sky Turbidity", &sun.sky_turbidity, 1.0f, 10.0f, "%.2f");
        sky_changed |= ImGui::SliderFloat("Atmosphere Density", &sun.atmosphere_density, 0.1f, 3.0f, "%.2f");
        sky_changed |= ImGui::SliderFloat("IBL Intensity", &sun.ibl_intensity, 0.0f, 2.5f, "%.2f");
        if (sky_changed) {
            ctx.mark_scene_dirty();
            ctx.mark_continuous_edit("Edit Sky & IBL");
        }
        if (ctx.pipeline) {
            const auto& ibl = ctx.pipeline->ibl_pass();
            ImGui::TextColored(
                theme::kTextMuted,
                "BRDF LUT: %dx%d RG16F (%.1f KB)  |  Horizon Fog: Dynamic",
                ibl.resolution(),
                ibl.resolution(),
                static_cast<double>(ibl.vram_bytes()) / 1024.0);
        }
    }

    if (ImGui::CollapsingHeader("Cascaded Shadows", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto& sun = scene.sun();
        bool sh_discrete = false;
        sh_discrete |= ImGui::Checkbox("Cast Shadows", &sun.cast_shadows);
        sh_discrete |= ImGui::Checkbox("Debug Cascade Tint", &sun.debug_cascades);
        static const char* kResLabels[] = {"1024 x 1024", "2048 x 2048", "4096 x 4096"};
        static constexpr std::uint32_t kResValues[] = {1024u, 2048u, 4096u};
        int res_idx = (sun.shadow_resolution <= 1024u) ? 0 : (sun.shadow_resolution <= 2048u ? 1 : 2);
        if (ImGui::Combo("Resolution", &res_idx, kResLabels, 3)) {
            sun.shadow_resolution = kResValues[res_idx];
            if (ctx.pipeline) {
                ctx.pipeline->resize_shadow_map(static_cast<int>(sun.shadow_resolution));
            }
            sh_discrete = true;
        }
        if (sh_discrete) {
            ctx.mark_scene_dirty();
            ctx.record_undo("Edit Shadows");
        }
        bool sh_cont = false;
        sh_cont |= ImGui::SliderFloat("Shadow Radius", &sun.shadow_radius, 30.0f, 300.0f, "%.0f m");
        sh_cont |= ImGui::SliderFloat("CSM Split Lambda", &sun.csm_lambda, 0.0f, 1.0f, "%.2f");
        sh_cont |= ImGui::SliderFloat("Bias", &sun.shadow_bias, 0.0001f, 0.0100f, "%.5f");
        if (sh_cont) {
            ctx.mark_scene_dirty();
            ctx.mark_continuous_edit("Edit Shadows");
        }
        if (ctx.pipeline) {
            const auto& sp = ctx.pipeline->shadow_pass();
            const auto& splits = sp.last_cascades().split_depths;
            ImGui::TextColored(
                theme::kTextMuted,
                "CSM: %zux%dx%d  |  Splits: %.0f / %.0f / %.0f m  |  VRAM: %.2f MB",
                sp.cascade_count(),
                sp.resolution(),
                sp.resolution(),
                static_cast<double>(splits[0]),
                static_cast<double>(splits[1]),
                static_cast<double>(splits[2]),
                static_cast<double>(sp.vram_bytes()) / (1024.0 * 1024.0));
        }
    }
}

void InspectorPanel::draw_terrain_section(EditorContext& ctx) {
    if (!ImGui::CollapsingHeader("Terrain Generator", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    auto& ts = ctx.runtime->scene().terrain();
    static const char* kQualityItems[] = {
        "Low (128x128)",
        "Medium (256x256)",
        "High (512x512)",
        "Ultra (768x768)",
    };
    bool terrain_changed = false;
    int quality_idx = static_cast<int>(ts.quality);
    if (ImGui::Combo("Quality", &quality_idx, kQualityItems, 4)) {
        ts.quality = static_cast<rhi::QualityPreset>(quality_idx);
        ctx.mark_scene_dirty();
        ctx.record_undo("Edit Terrain");
    }
    terrain_changed |= ImGui::DragFloat("World Size", &ts.world_size, 2.0f, 64.0f, 1024.0f, "%.0f m");
    terrain_changed |= ImGui::SliderFloat("Max Height", &ts.max_height, 4.0f, 140.0f, "%.1f m");

    const std::uint32_t seed_step = 1u;
    terrain_changed |= ImGui::InputScalar("Seed", ImGuiDataType_U32, &ts.seed, &seed_step);
    int octaves_i = static_cast<int>(ts.octaves);
    if (ImGui::SliderInt("Octaves", &octaves_i, 1, 8)) {
        ts.octaves = static_cast<std::uint32_t>(octaves_i);
        terrain_changed = true;
    }
    if (terrain_changed) {
        ctx.mark_scene_dirty();
        ctx.mark_continuous_edit("Edit Terrain");
    }

    if (ImGui::Button("Regenerate", ImVec2(-FLT_MIN, 0.0f))) {
        ctx.runtime->mark_terrain_dirty();
    }

    if (ctx.pipeline && ctx.pipeline->renderer()) {
        const auto* r = ctx.pipeline->renderer();
        ImGui::TextColored(
            theme::kTextMuted,
            "Triangles: %u  |  Mesh VRAM: %.2f MB",
            r->triangle_count(),
            static_cast<double>(r->vram_bytes()) / (1024.0 * 1024.0));
    }
}

void InspectorPanel::draw_swarm_section(EditorContext& ctx) {
    if (!ImGui::CollapsingHeader("Entity Swarm (Rust SoA ECS)", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    auto& sw = ctx.runtime->scene().swarm();
    int count_i = static_cast<int>(sw.entity_count);
    if (ImGui::SliderInt("Entity Count", &count_i, 0, static_cast<int>(IRIGE_ECS_MAX_ENTITIES))) {
        sw.entity_count = static_cast<std::uint32_t>(std::max(0, count_i));
        ctx.runtime->respawn_swarm();
        ctx.mark_scene_dirty();
        ctx.mark_continuous_edit("Edit Swarm");
    }

    struct PresetBtn {
        const char* label;
        std::uint32_t count;
    };
    constexpr PresetBtn kPresets[] = {{"1K", 1000u}, {"10K", 10000u}, {"25K", 25000u}, {"50K", 50000u}};
    for (const auto& preset : kPresets) {
        if (ImGui::Button(preset.label)) {
            sw.entity_count = preset.count;
            ctx.runtime->respawn_swarm();
            ctx.mark_scene_dirty();
            ctx.record_undo("Edit Swarm");
        }
        ImGui::SameLine();
    }
    if (ImGui::Button("Respawn")) {
        ctx.runtime->respawn_swarm();
    }

    if (ImGui::Checkbox("GPU Compute Culling", &sw.use_gpu_culling)) {
        ctx.mark_scene_dirty();
        ctx.record_undo("Edit Swarm");
    }
    if (ImGui::Checkbox("Frustum Culling", &sw.frustum_culling)) {
        ctx.mark_scene_dirty();
        ctx.record_undo("Edit Swarm");
    }
    if (ImGui::SliderFloat("LOD1 Distance", &sw.lod1_distance, 5.0f, 150.0f, "%.1f m")) {
        sw.lod2_distance = std::max(sw.lod2_distance, sw.lod1_distance + 5.0f);
        ctx.mark_scene_dirty();
        ctx.mark_continuous_edit("Edit Swarm");
    }
    if (ImGui::SliderFloat("LOD2 Distance", &sw.lod2_distance, 15.0f, 320.0f, "%.1f m")) {
        sw.lod2_distance = std::max(sw.lod2_distance, sw.lod1_distance + 5.0f);
        ctx.mark_scene_dirty();
        ctx.mark_continuous_edit("Edit Swarm");
    }
    if (ImGui::SliderFloat("Simulation Speed", &sw.sim_speed, 0.0f, 3.0f, "%.2fx")) {
        ctx.mark_scene_dirty();
        ctx.mark_continuous_edit("Edit Swarm");
    }

    const rhi::RenderStats stats = ctx.pipeline ? ctx.pipeline->last_stats() : rhi::RenderStats{};
    const std::size_t gpu_bytes = ctx.pipeline
        ? (ctx.pipeline->instanced_pass().vram_bytes() +
           ctx.pipeline->gpu_cull_pass().vram_bytes() +
           ctx.pipeline->mesh_library().vram_bytes())
        : 0u;
    const char* cull_mode = (sw.use_gpu_culling && ctx.pipeline && ctx.pipeline->gpu_cull_pass().is_valid())
        ? "GPU" : "CPU";
    ImGui::TextColored(
        theme::kTextMuted,
        "Mode: %s  |  Visible: %u / %u  |  Draws: %u  |  SSBO: %.2f MB",
        cull_mode,
        stats.visible_entities,
        ctx.runtime->last_total_entities(),
        stats.draw_calls,
        static_cast<double>(gpu_bytes) / (1024.0 * 1024.0));
}

void InspectorPanel::draw_mesh_section(EditorContext& ctx, scene::SceneNode& node) {
    if (!ImGui::CollapsingHeader("Mesh Instance (glTF 2.0 / PBR)", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    const assets::GpuMeshModel* model = detail::draw_model_assignment_controls(
        ctx,
        node,
        "assets/models/sample_pillar.glb",
        "No valid glTF model loaded.",
        theme::kWarnAmber);

    bool mat_cont = false;
    mat_cont |= ImGui::ColorEdit3("Albedo Tint", &node.albedo_tint.x);
    mat_cont |= ImGui::SliderFloat("Metallic Scale", &node.metallic_scale, 0.0f, 2.0f, "%.2f");
    mat_cont |= ImGui::SliderFloat("Roughness Scale", &node.roughness_scale, 0.05f, 2.0f, "%.2f");
    if (mat_cont) {
        ctx.mark_scene_dirty();
        ctx.mark_continuous_edit("Edit Material");
    }
    if (ImGui::Checkbox("Cast Shadows", &node.cast_shadows)) {
        ctx.mark_scene_dirty();
        ctx.record_undo("Edit Material");
    }
    detail::draw_model_metrics(model);
}

}  // namespace irige::editor
