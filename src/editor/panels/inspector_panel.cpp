#include "editor/panels/inspector_panel.hpp"

#include <algorithm>
#include <cfloat>
#include <cstddef>
#include <cstdint>
#include <imgui.h>
#include <glm/glm.hpp>

#include "animation/animation_player.hpp"
#include "assets/skeleton.hpp"
#include "editor/theme.hpp"
#include "irige/c_api.h"

namespace irige::editor {

namespace {

ImVec4 status_color(scripting::ScriptStatus status) noexcept {
    switch (status) {
        case scripting::ScriptStatus::Unloaded: return theme::kTextMuted;
        case scripting::ScriptStatus::Loaded:   return theme::kAccentBlueHover;
        case scripting::ScriptStatus::Running:  return theme::kSuccessGreen;
        case scripting::ScriptStatus::Paused:   return theme::kWarnAmber;
        case scripting::ScriptStatus::Error:    return theme::kErrorRed;
    }
    return theme::kTextMuted;
}

const assets::GpuMeshModel* draw_model_assignment_controls(
    EditorContext& ctx,
    scene::SceneNode& node,
    const char* hint,
    const char* empty_msg,
    const ImVec4& empty_col) {
    const bool enter_model = ImGui::InputTextWithHint(
        "Model Path",
        hint,
        node.asset_path,
        sizeof(node.asset_path),
        ImGuiInputTextFlags_EnterReturnsTrue);

    if (enter_model || ImGui::Button("Load / Apply Model")) {
        if (ctx.assign_node_model(node, node.asset_path)) {
            ctx.mark_scene_dirty();
            ctx.record_undo("Assign Model");
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear Model")) {
        ctx.assign_node_model(node, "");
        ctx.mark_scene_dirty();
        ctx.record_undo("Clear Model");
    }

    const assets::GpuMeshModel* model =
        ctx.pipeline ? ctx.pipeline->cached_model(node.model_cache_idx) : nullptr;
    if (!model) {
        const assets::StreamStatus stream_st = ctx.pipeline
            ? ctx.pipeline->node_streaming_status(node)
            : assets::StreamStatus::Idle;
        if (stream_st == assets::StreamStatus::Pending ||
            stream_st == assets::StreamStatus::Decoded) {
            ImGui::TextColored(theme::kAccentBlueHover, "[Streaming] Loading '%s'...", node.asset_path);
        } else if (stream_st == assets::StreamStatus::Failed) {
            char err_buf[256];
            if (ctx.pipeline && ctx.pipeline->copy_node_streaming_error(node, err_buf, sizeof(err_buf))) {
                ImGui::TextColored(theme::kErrorRed, "[Streaming Error] %s", err_buf);
            } else {
                ImGui::TextColored(theme::kErrorRed, "[Streaming Error] Failed to load model.");
            }
        } else {
            ImGui::TextColored(empty_col, "%s", empty_msg);
        }
    }
    return model;
}

void draw_model_metrics(const assets::GpuMeshModel* model) {
    if (!model) {
        return;
    }
    ImGui::TextColored(
        theme::kTextMuted,
        "Prims: %zu  |  Tris: %u  |  Textures: %zu  |  VRAM: %.2f MB",
        model->primitives.size(),
        model->total_triangles,
        model->textures.size(),
        static_cast<double>(model->total_vram_bytes) / (1024.0 * 1024.0));
}

}  // namespace

void InspectorPanel::draw_transform_section(EditorContext& ctx, scene::SceneNode& node) {
    if (!ImGui::CollapsingHeader("Transform", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    auto& scene = ctx.runtime->scene();
    bool xform_changed = false;
    xform_changed |= ImGui::DragFloat3("Position", &node.transform.position.x, 0.25f);
    xform_changed |= ImGui::DragFloat3("Rotation", &node.transform.rotation_deg.x, 0.5f);
    xform_changed |= ImGui::DragFloat3("Scale", &node.transform.scale.x, 0.05f, 0.01f, 100.0f);

    if (xform_changed) {
        if (node.id == scene.camera_node_id()) {
            scene.sync_to_camera(ctx.runtime->camera());
        } else if (node.id == scene.sun_node_id()) {
            scene.sync_to_sun_from_node();
        }
        if (node.type == scene::NodeType::MeshInstance) {
            ctx.runtime->mark_colliders_dirty();
        } else if (node.type == scene::NodeType::CharacterBody3D) {
            node.character_state.position[0] = node.transform.position.x;
            node.character_state.position[1] = node.transform.position.y;
            node.character_state.position[2] = node.transform.position.z;
        }
        ctx.mark_scene_dirty();
        ctx.mark_continuous_edit("Edit Transform");
    }
}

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

    if (ImGui::CollapsingHeader("Shadow Settings", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto& sun = scene.sun();
        bool sh_discrete = false;
        sh_discrete |= ImGui::Checkbox("Cast Shadows", &sun.cast_shadows);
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
        sh_cont |= ImGui::SliderFloat("Bias", &sun.shadow_bias, 0.0001f, 0.0100f, "%.5f");
        if (sh_cont) {
            ctx.mark_scene_dirty();
            ctx.mark_continuous_edit("Edit Shadows");
        }
        if (ctx.pipeline) {
            const auto& sp = ctx.pipeline->shadow_pass();
            ImGui::TextColored(
                theme::kTextMuted,
                "Shadow Map: %dx%d  |  VRAM: %.2f MB",
                sp.resolution(),
                sp.resolution(),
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

    if (ImGui::Button("1K")) {
        sw.entity_count = 1000u;
        ctx.runtime->respawn_swarm();
        ctx.mark_scene_dirty();
        ctx.record_undo("Edit Swarm");
    }
    ImGui::SameLine();
    if (ImGui::Button("5K")) {
        sw.entity_count = 5000u;
        ctx.runtime->respawn_swarm();
        ctx.mark_scene_dirty();
        ctx.record_undo("Edit Swarm");
    }
    ImGui::SameLine();
    if (ImGui::Button("10K")) {
        sw.entity_count = 10000u;
        ctx.runtime->respawn_swarm();
        ctx.mark_scene_dirty();
        ctx.record_undo("Edit Swarm");
    }
    ImGui::SameLine();
    if (ImGui::Button("Respawn")) {
        ctx.runtime->respawn_swarm();
    }

    if (ImGui::Checkbox("Frustum Culling", &sw.frustum_culling)) {
        ctx.mark_scene_dirty();
        ctx.record_undo("Edit Swarm");
    }
    if (ImGui::SliderFloat("Simulation Speed", &sw.sim_speed, 0.0f, 3.0f, "%.2fx")) {
        ctx.mark_scene_dirty();
        ctx.mark_continuous_edit("Edit Swarm");
    }

    const rhi::RenderStats stats = ctx.pipeline ? ctx.pipeline->last_stats() : rhi::RenderStats{};
    const std::size_t gpu_bytes = ctx.pipeline
        ? (ctx.pipeline->instanced_pass().vram_bytes() + ctx.pipeline->mesh_library().vram_bytes())
        : 0u;
    ImGui::TextColored(
        theme::kTextMuted,
        "Visible: %u / %u  |  Draws: %u  |  GPU SSBO: %.2f MB",
        stats.visible_entities,
        ctx.runtime->last_total_entities(),
        stats.draw_calls,
        static_cast<double>(gpu_bytes) / (1024.0 * 1024.0));
}

void InspectorPanel::draw_mesh_section(EditorContext& ctx, scene::SceneNode& node) {
    if (!ImGui::CollapsingHeader("Mesh Instance (glTF 2.0 / PBR)", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    const assets::GpuMeshModel* model = draw_model_assignment_controls(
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
    draw_model_metrics(model);
}

void InspectorPanel::draw_character_section(EditorContext& ctx, scene::SceneNode& node) {
    if (ImGui::CollapsingHeader("Character Physics", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto& ch = node.character;
        bool ch_cont = false;
        ch_cont |= ImGui::SliderFloat("Capsule Radius", &ch.capsule_radius, 0.25f, 1.25f, "%.2f m");
        ch_cont |= ImGui::SliderFloat("Capsule Height", &ch.capsule_height, 1.00f, 3.20f, "%.2f m");
        ch_cont |= ImGui::SliderFloat("Move Speed", &ch.move_speed, 1.5f, 20.0f, "%.1f m/s");
        ch_cont |= ImGui::SliderFloat("Sprint Speed", &ch.sprint_speed, 3.0f, 30.0f, "%.1f m/s");
        ch_cont |= ImGui::SliderFloat("Jump Velocity", &ch.jump_velocity, 2.0f, 20.0f, "%.1f m/s");
        ch_cont |= ImGui::SliderFloat("Gravity", &ch.gravity, 5.0f, 45.0f, "%.1f m/s^2");
        ch_cont |= ImGui::SliderFloat("Max Slope", &ch.max_slope_deg, 15.0f, 75.0f, "%.0f deg");
        if (ch_cont) {
            ctx.mark_scene_dirty();
            ctx.mark_continuous_edit("Edit Character");
        }
        if (ImGui::Button("Ground To Terrain")) {
            const float gh = ctx.runtime->sample_terrain_height(
                node.transform.position.x, node.transform.position.z);
            node.transform.position.y = gh;
            node.character_state.position[0] = node.transform.position.x;
            node.character_state.position[1] = gh;
            node.character_state.position[2] = node.transform.position.z;
            node.character_state.velocity[0] = 0.0f;
            node.character_state.velocity[1] = 0.0f;
            node.character_state.velocity[2] = 0.0f;
            node.character_state.is_grounded = 1u;
            node.character_state.on_steep_slope = 0u;
            ctx.mark_scene_dirty();
            ctx.record_undo("Ground Character");
        }
        ImGui::TextColored(
            theme::kTextMuted,
            "Grounded: %s  |  Steep: %s  |  Vel: (%.1f, %.1f, %.1f)",
            node.character_state.is_grounded != 0 ? "Yes" : "No",
            node.character_state.on_steep_slope != 0 ? "Yes" : "No",
            node.character_state.velocity[0],
            node.character_state.velocity[1],
            node.character_state.velocity[2]);
    }

    if (ImGui::CollapsingHeader("Spring-Arm Follow Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto& ch = node.character;
        if (ImGui::Checkbox("Follow In Play Mode", &ch.follow_camera)) {
            ctx.mark_scene_dirty();
            ctx.record_undo("Edit Camera Arm");
        }
        bool cam_arm_cont = false;
        cam_arm_cont |= ImGui::SliderFloat("Arm Length", &ch.arm_length, 2.0f, 18.0f, "%.1f m");
        cam_arm_cont |= ImGui::SliderFloat("Pivot Height", &ch.pivot_height, 0.5f, 3.0f, "%.2f m");
        cam_arm_cont |= ImGui::SliderFloat("Shoulder Offset", &ch.shoulder_offset, -1.5f, 1.5f, "%.2f m");
        cam_arm_cont |= ImGui::SliderFloat("Camera Lag Speed", &ch.lag_speed, 1.0f, 24.0f, "%.1f");
        if (cam_arm_cont) {
            ctx.mark_scene_dirty();
            ctx.mark_continuous_edit("Edit Camera Arm");
        }
    }

    if (ImGui::CollapsingHeader("Character Appearance", ImGuiTreeNodeFlags_DefaultOpen)) {
        const assets::GpuMeshModel* model = draw_model_assignment_controls(
            ctx,
            node,
            "assets/models/sample_character.glb",
            "Using fallback procedural capsule mesh.",
            theme::kTextMuted);

        bool app_cont = false;
        app_cont |= ImGui::ColorEdit3("Albedo Tint", &node.albedo_tint.x);
        if (model) {
            app_cont |= ImGui::SliderFloat("Metallic Scale", &node.metallic_scale, 0.0f, 2.0f, "%.2f");
        }
        app_cont |= ImGui::SliderFloat("Roughness Scale", &node.roughness_scale, 0.05f, 2.0f, "%.2f");
        if (app_cont) {
            ctx.mark_scene_dirty();
            ctx.mark_continuous_edit("Edit Appearance");
        }
        if (ImGui::Checkbox("Cast Shadows", &node.cast_shadows)) {
            ctx.mark_scene_dirty();
            ctx.record_undo("Edit Appearance");
        }
        draw_model_metrics(model);
    }
}

void InspectorPanel::draw_animation_section(
    EditorContext& ctx,
    scene::SceneNode& node,
    const assets::Skeleton& skeleton) {
    if (!ImGui::CollapsingHeader("AnimationPlayer (Skeletal)", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }

    ImGui::TextColored(
        theme::kTextMuted,
        "Bones: %zu  |  Clips: %zu",
        skeleton.bone_count(),
        skeleton.clips.size());

    if (skeleton.clips.empty()) {
        ImGui::TextColored(theme::kWarnAmber, "Rigged skeleton loaded (no animation clips).");
        return;
    }

    auto clip_getter = [](void* data, int idx) -> const char* {
        const auto* sk = static_cast<const assets::Skeleton*>(data);
        if (!sk || idx < 0 || static_cast<std::size_t>(idx) >= sk->clips.size()) {
            return "<invalid>";
        }
        const char* clip_name = sk->clips[static_cast<std::size_t>(idx)].name;
        return (clip_name[0] != '\0') ? clip_name : "<unnamed clip>";
    };

    int selected_clip = std::clamp(
        node.animation.clip_index,
        0,
        static_cast<int>(skeleton.clips.size()) - 1);
    if (ImGui::Combo(
            "Animation Clip",
            &selected_clip,
            clip_getter,
            const_cast<void*>(static_cast<const void*>(&skeleton)),
            static_cast<int>(skeleton.clips.size()))) {
        ctx.runtime->play_node_animation(node.id, selected_clip, node.animation.crossfade_duration);
        ctx.mark_scene_dirty();
        ctx.record_undo("Change Animation Clip");
    }

    if (ImGui::Button(node.animation.playing ? "Pause##AnimPlay" : "Play##AnimPlay")) {
        node.animation.playing = !node.animation.playing;
        ctx.runtime->sync_node_animation(node);
        ctx.mark_scene_dirty();
        ctx.record_undo("Edit Animation");
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("Loop##AnimLoop", &node.animation.looping)) {
        ctx.runtime->sync_node_animation(node);
        ctx.mark_scene_dirty();
        ctx.record_undo("Edit Animation");
    }

    if (ImGui::SliderFloat("Speed", &node.animation.playback_speed, 0.1f, 3.0f, "%.2fx")) {
        ctx.runtime->sync_node_animation(node);
        ctx.mark_scene_dirty();
        ctx.mark_continuous_edit("Edit Animation");
    }
    if (ImGui::SliderFloat("Crossfade", &node.animation.crossfade_duration, 0.0f, 1.0f, "%.2f s")) {
        ctx.mark_scene_dirty();
        ctx.mark_continuous_edit("Edit Animation");
    }

    const animation::AnimationPlayer* ap = ctx.runtime->find_animation_player(node.id);
    const float clip_dur = std::max(
        0.01f,
        skeleton.clips[static_cast<std::size_t>(selected_clip)].duration);
    float anim_time = ap ? std::clamp(ap->current_time(), 0.0f, clip_dur) : 0.0f;
    if (ImGui::SliderFloat("Timeline", &anim_time, 0.0f, clip_dur, "%.2f s")) {
        ctx.runtime->set_node_animation_time(node.id, anim_time);
    }
    ImGui::SameLine();
    ImGui::TextColored(theme::kTextMuted, "/ %.2fs", clip_dur);

    const bool has_blend = (ap && ap->is_blending());
    const int from_clip = has_blend ? ap->previous_clip() : selected_clip;
    const int to_clip = ap ? ap->current_clip() : selected_clip;
    const float blend_pct = has_blend ? (ap->blend_alpha() * 100.0f) : 100.0f;
    const char* anim_state = has_blend
        ? "Crossfade"
        : (node.animation.playing ? "Playing  " : "Paused   ");
    ImGui::TextColored(
        has_blend ? theme::kAccentBlueHover : theme::kTextMuted,
        "State: %s (%d -> %d, %3.0f%%)",
        anim_state,
        from_clip,
        to_clip,
        static_cast<double>(blend_pct));
}

void InspectorPanel::draw_audio_section(EditorContext& ctx, scene::SceneNode& node) {
    if (!ImGui::CollapsingHeader("AudioSource3D (Spatial Audio)", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    auto& audio = ctx.runtime->audio_engine();
    auto& au = node.audio;

    const bool enter_clip = ImGui::InputTextWithHint(
        "Audio Clip",
        "assets/audio/beacon_chime.wav",
        au.audio_path,
        sizeof(au.audio_path),
        ImGuiInputTextFlags_EnterReturnsTrue);

    if (enter_clip || ImGui::Button("Load / Apply")) {
        ctx.runtime->sync_audio_source(node);
        ctx.mark_scene_dirty();
        ctx.record_undo("Assign Audio");
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear Clip")) {
        au.audio_path[0] = '\0';
        ctx.runtime->sync_audio_source(node);
        ctx.mark_scene_dirty();
        ctx.record_undo("Clear Audio");
    }

    bool au_cont = false;
    au_cont |= ImGui::SliderFloat("Volume", &au.volume, 0.0f, 2.0f, "%.2f");
    au_cont |= ImGui::SliderFloat("Pitch", &au.pitch, 0.25f, 3.0f, "%.2f");
    au_cont |= ImGui::DragFloat("Min Distance", &au.min_distance, 0.25f, 0.1f, 100.0f, "%.1f m");
    if (au.max_distance < au.min_distance + 0.5f) {
        au.max_distance = au.min_distance + 0.5f;
    }
    au_cont |= ImGui::DragFloat("Max Distance", &au.max_distance, 0.5f, au.min_distance + 0.5f, 500.0f, "%.1f m");
    if (au_cont) {
        ctx.mark_scene_dirty();
        ctx.mark_continuous_edit("Edit Audio");
    }
    bool au_disc = false;
    au_disc |= ImGui::Checkbox("3D Spatialized", &au.spatialized);
    ImGui::SameLine();
    au_disc |= ImGui::Checkbox("Loop", &au.looping);
    ImGui::SameLine();
    au_disc |= ImGui::Checkbox("Autoplay", &au.autoplay);
    if (au_disc) {
        ctx.mark_scene_dirty();
        ctx.record_undo("Edit Audio");
    }

    const bool has_clip = (au.audio_path[0] != '\0');
    ImGui::BeginDisabled(!has_clip || !node.active);
    if (ImGui::Button("Preview Play")) {
        if (!audio.is_node_loaded(node.id)) {
            ctx.runtime->sync_audio_source(node);
        }
        audio.play_node(node.id);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!audio.is_node_playing(node.id));
    if (ImGui::Button("Stop")) {
        audio.stop_node(node.id);
    }
    ImGui::EndDisabled();

    const char* status_txt = "No clip assigned";
    ImVec4 status_col = theme::kTextMuted;
    if (audio.is_node_playing(node.id)) {
        status_txt = audio.is_null_backend() ? "Playing (Null Backend)" : "Playing";
        status_col = theme::kSuccessGreen;
    } else if (audio.is_node_loaded(node.id)) {
        status_txt = audio.is_null_backend() ? "Ready (Null Backend)" : "Ready";
        status_col = theme::kAccentBlueHover;
    } else if (audio.is_node_failed(node.id)) {
        status_txt = "Failed to decode audio clip";
        status_col = theme::kErrorRed;
    }
    ImGui::Text("Audio:");
    ImGui::SameLine();
    ImGui::TextColored(status_col, "%s", status_txt);
}

void InspectorPanel::draw_script_section(
    EditorContext& ctx,
    scene::SceneNode& node,
    bool is_playing,
    bool is_paused) {
    if (!ImGui::CollapsingHeader("Native Script", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    auto& host = ctx.runtime->script_host();
    const bool is_sim_active = is_playing || is_paused;

    if (ImGui::Checkbox("Script Enabled", &node.script_enabled)) {
        host.sync_node(node.id, node.script_path, node.script_enabled,
                       is_sim_active && node.active, node.active);
        if (is_paused) {
            host.pause_all();
        }
        ctx.mark_scene_dirty();
        ctx.record_undo("Edit Script");
    }

    const bool enter_pressed = ImGui::InputTextWithHint(
        "Library Path",
        "scripts/rust_day_cycle",
        node.script_path,
        sizeof(node.script_path),
        ImGuiInputTextFlags_EnterReturnsTrue);

    if (enter_pressed || ImGui::Button("Load / Apply")) {
        host.sync_node(node.id, node.script_path, node.script_enabled,
                       is_sim_active && node.active, node.active);
        if (is_paused) {
            host.pause_all();
        }
        ctx.mark_scene_dirty();
        ctx.record_undo("Assign Script");
    }
    ImGui::SameLine();
    if (ImGui::Button("Detach")) {
        node.script_path[0] = '\0';
        host.unload_node(node.id);
        ctx.mark_scene_dirty();
        ctx.record_undo("Detach Script");
    }

    const auto slot = host.query_slot(node.id);
    ImGui::Text("Status:");
    ImGui::SameLine();
    ImGui::TextColored(status_color(slot.status), "%s", scripting::script_status_label(slot.status));
    if (!slot.detail.empty()) {
        ImGui::TextWrapped("%.*s", static_cast<int>(slot.detail.size()), slot.detail.data());
    }
}

void InspectorPanel::draw(EditorContext& ctx) {
    ImGui::Begin("Inspector");

    if (!ctx.runtime) {
        ImGui::End();
        return;
    }

    auto& scene = ctx.runtime->scene();
    scene::SceneNode* node = scene.find_node(ctx.selected_node_id);
    if (!node) {
        ImGui::TextColored(theme::kTextMuted, "Select a node in the Scene Tree.");
        ImGui::End();
        return;
    }

    if (node->id == scene.camera_node_id()) {
        scene.sync_from_camera(ctx.runtime->camera());
    }

    const auto sim_state = ctx.runtime->simulation_state();
    const bool is_playing = (sim_state == runtime::SimulationState::Playing);
    const bool is_paused = (sim_state == runtime::SimulationState::Paused);

    ImGui::TextColored(theme::kAccentBlueHover, "%s", scene::node_type_label(node->type));
    ImGui::SameLine();
    if (ImGui::Checkbox("Active", &node->active)) {
        ctx.runtime->script_host().set_node_active(node->id, node->active, is_playing, is_paused);
        if (node->type == scene::NodeType::MeshInstance) {
            ctx.runtime->mark_colliders_dirty();
        }
        ctx.mark_scene_dirty();
        ctx.record_undo("Toggle Active");
    }

    if (is_core_scene_node(scene, node->id)) {
        ImGui::Text("Name: %s", node->name);
    } else if (ImGui::InputText("Name", node->name, sizeof(node->name))) {
        ctx.mark_scene_dirty();
        ctx.mark_continuous_edit("Rename Node");
    }

    ImGui::Separator();

    draw_transform_section(ctx, *node);

    if (node->id == scene.camera_node_id()) {
        draw_camera_section(ctx);
    }
    if (node->id == scene.sun_node_id()) {
        draw_sun_section(ctx, *node);
    }
    if (node->id == scene.terrain_node_id()) {
        draw_terrain_section(ctx);
    }
    if (node->id == scene.swarm_node_id()) {
        draw_swarm_section(ctx);
    }
    if (node->type == scene::NodeType::MeshInstance) {
        draw_mesh_section(ctx, *node);
    }
    if (node->type == scene::NodeType::CharacterBody3D) {
        draw_character_section(ctx, *node);
    }
    if (node->type == scene::NodeType::MeshInstance ||
        node->type == scene::NodeType::CharacterBody3D) {
        if (const assets::Skeleton* skel = ctx.runtime->lookup_node_skeleton(*node);
            skel && !skel->empty()) {
            draw_animation_section(ctx, *node, *skel);
        }
    }
    if (node->type == scene::NodeType::AudioSource3D) {
        draw_audio_section(ctx, *node);
    }

    draw_script_section(ctx, *node, is_playing, is_paused);

    ImGui::End();
}

}  // namespace irige::editor
