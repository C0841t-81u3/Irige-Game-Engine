#include "editor/panels/scene_tree_panel.hpp"

#include <cstdint>
#include <cstdio>
#include <imgui.h>

#include "editor/theme.hpp"

namespace irige::editor {

namespace {

const char* node_badge(scene::NodeType type) noexcept {
    switch (type) {
        case scene::NodeType::Root:             return "[Root]";
        case scene::NodeType::Camera:           return "[Cam]";
        case scene::NodeType::DirectionalLight: return "[Sun]";
        case scene::NodeType::Terrain:          return "[Mesh]";
        case scene::NodeType::EntitySwarm:      return "[Swarm]";
        case scene::NodeType::MeshInstance:     return "[GLTF]";
        case scene::NodeType::CharacterBody3D:  return "[Body]";
        case scene::NodeType::AudioSource3D:    return "[Audio]";
        case scene::NodeType::Empty:            return "[Node]";
    }
    return "[Node]";
}

}  // namespace

void SceneTreePanel::draw_node_recursive(EditorContext& ctx, const scene::SceneNode& node) {
    auto& scene = ctx.runtime->scene();

    bool has_children = false;
    for (const auto& candidate : scene.nodes()) {
        if (candidate.parent_id == node.id) {
            has_children = true;
            break;
        }
    }

    ImGuiTreeNodeFlags flags =
        ImGuiTreeNodeFlags_OpenOnArrow |
        ImGuiTreeNodeFlags_SpanAvailWidth |
        ImGuiTreeNodeFlags_DefaultOpen;
    if (!has_children) {
        flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    }
    if (node.id == ctx.selected_node_id) {
        flags |= ImGuiTreeNodeFlags_Selected;
    }

    char label[128];
    std::snprintf(label, sizeof(label), "%s  %s", node_badge(node.type), node.name);

    const bool dimmed = !node.active;
    if (dimmed) {
        ImGui::PushStyleColor(ImGuiCol_Text, theme::kTextMuted);
    }

    const bool open = ImGui::TreeNodeEx(
        reinterpret_cast<const void*>(static_cast<std::uintptr_t>(node.id)),
        flags,
        "%s",
        label);

    if (dimmed) {
        ImGui::PopStyleColor();
    }

    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
        ctx.selected_node_id = node.id;
    }

    if (has_children && open) {
        for (const auto& child : scene.nodes()) {
            if (child.parent_id == node.id) {
                draw_node_recursive(ctx, child);
            }
        }
        ImGui::TreePop();
    }
}

void SceneTreePanel::draw(EditorContext& ctx) {
    ImGui::Begin("Scene Tree");

    if (!ctx.runtime) {
        ImGui::End();
        return;
    }

    auto& scene = ctx.runtime->scene();

    if (ImGui::Button("+ Add Node")) {
        ImGui::OpenPopup("AddNodePopup");
    }

    if (ImGui::BeginPopup("AddNodePopup")) {
        const scene::NodeId parent = (ctx.selected_node_id != scene::kInvalidNodeId)
            ? ctx.selected_node_id
            : scene.root_id();

        if (ImGui::MenuItem("Node3D (Empty)")) {
            (void)spawn_editor_node(ctx, scene::NodeType::Empty, parent, "Node3D", "Add Node3D");
        }
        if (ImGui::MenuItem("Camera3D")) {
            (void)spawn_editor_node(ctx, scene::NodeType::Camera, parent, "Camera", "Add Camera3D");
        }
        if (ImGui::MenuItem("DirectionalLight")) {
            (void)spawn_editor_node(ctx, scene::NodeType::DirectionalLight, parent, "Light", "Add Light");
        }
        if (ImGui::MenuItem("MeshInstance (glTF)")) {
            (void)spawn_editor_node(ctx, scene::NodeType::MeshInstance, parent, "Mesh", "Add MeshInstance");
        }
        if (ImGui::MenuItem("CharacterBody3D")) {
            (void)spawn_editor_node(ctx, scene::NodeType::CharacterBody3D, parent, "Character", "Add CharacterBody3D");
        }
        if (ImGui::MenuItem("AudioSource3D")) {
            (void)spawn_editor_node(ctx, scene::NodeType::AudioSource3D, parent, "AudioSource", "Add AudioSource3D");
        }
        ImGui::EndPopup();
    }

    const bool can_remove = !is_core_scene_node(scene, ctx.selected_node_id) &&
                            ctx.selected_node_id != scene::kInvalidNodeId;
    ImGui::SameLine();
    ImGui::BeginDisabled(!can_remove);
    if (ImGui::Button("Remove")) {
        if (scene.remove_node(ctx.selected_node_id)) {
            ctx.runtime->script_host().prune_missing_nodes(scene);
            ctx.runtime->audio_engine().prune_missing_nodes(scene);
            ctx.selected_node_id = scene.root_id();
            ctx.runtime->mark_colliders_dirty();
            ctx.mark_scene_dirty();
            ctx.record_undo("Remove Node");
        }
    }
    ImGui::EndDisabled();

    ImGui::Separator();

    ImGui::BeginChild("##SceneTreeList", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
    if (const scene::SceneNode* root = scene.find_node(scene.root_id())) {
        draw_node_recursive(ctx, *root);
    }
    ImGui::EndChild();

    ImGui::End();
}

}  // namespace irige::editor
