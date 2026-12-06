#include "editor/panels/inspector_panel_internal.hpp"

#include <algorithm>
#include <imgui.h>

#include "animation/animation_player.hpp"
#include "assets/skeleton.hpp"
#include "editor/theme.hpp"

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

}  // namespace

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
        const assets::GpuMeshModel* model = detail::draw_model_assignment_controls(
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
        detail::draw_model_metrics(model);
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

}  // namespace irige::editor
