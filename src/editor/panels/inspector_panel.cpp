#include "editor/panels/inspector_panel_internal.hpp"

#include <imgui.h>

#include "assets/skeleton.hpp"
#include "editor/theme.hpp"

namespace irige::editor {

namespace detail {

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

}  // namespace detail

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

void InspectorPanel::draw(EditorContext& ctx) {
    if (!ctx.inspector_visible) {
        return;
    }
    if (!ImGui::Begin("Inspector", &ctx.inspector_visible, ImGuiWindowFlags_NoFocusOnAppearing)) {
        ImGui::End();
        return;
    }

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
