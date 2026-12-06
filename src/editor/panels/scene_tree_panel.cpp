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

        auto create_with_type = [&](scene::NodeType type, const char* prefix) -> bool {
            char name_buf[64];
            std::snprintf(name_buf, sizeof(name_buf), "%s_%u", prefix, ctx.added_node_counter++);
            const scene::NodeId created = scene.add_node(name_buf, type, parent);
            if (created != scene::kInvalidNodeId) {
                ctx.selected_node_id = created;
                ctx.mark_scene_dirty();
                char log_buf[128];
                std::snprintf(log_buf, sizeof(log_buf), "[Scene] Added node '%s'", name_buf);
                ctx.log_message(IRIGE_LOG_INFO, log_buf);
                return true;
            }
            ctx.log_message(IRIGE_LOG_WARN, "[Scene] Maximum node capacity reached");
            return false;
        };

        if (ImGui::MenuItem("Node3D (Empty)")) {
            if (create_with_type(scene::NodeType::Empty, "Node3D")) {
                ctx.record_undo("Add Node3D");
            }
        }
        if (ImGui::MenuItem("Camera3D")) {
            if (create_with_type(scene::NodeType::Camera, "Camera")) {
                ctx.record_undo("Add Camera3D");
            }
        }
        if (ImGui::MenuItem("DirectionalLight")) {
            if (create_with_type(scene::NodeType::DirectionalLight, "Light")) {
                ctx.record_undo("Add Light");
            }
        }
        if (ImGui::MenuItem("MeshInstance (glTF)")) {
            if (create_with_type(scene::NodeType::MeshInstance, "Mesh")) {
                if (scene::SceneNode* added = scene.find_node(ctx.selected_node_id)) {
                    added->transform.position = ctx.spawn_position_ahead(22.0f);
                    ctx.runtime->mark_colliders_dirty();
                }
                ctx.record_undo("Add MeshInstance");
            }
        }
        if (ImGui::MenuItem("CharacterBody3D")) {
            if (create_with_type(scene::NodeType::CharacterBody3D, "Character")) {
                if (scene::SceneNode* added = scene.find_node(ctx.selected_node_id)) {
                    const glm::vec3 pos = ctx.spawn_position_ahead(12.0f);
                    added->transform.position = pos;
                    added->albedo_tint = glm::vec3{0.22f, 0.70f, 0.92f};
                    added->character_state.position[0] = pos.x;
                    added->character_state.position[1] = pos.y;
                    added->character_state.position[2] = pos.z;
                    added->character_state.floor_normal[0] = 0.0f;
                    added->character_state.floor_normal[1] = 1.0f;
                    added->character_state.floor_normal[2] = 0.0f;
                    added->character_state.is_grounded = 1u;

                    bool another_follow = false;
                    for (const auto& existing : scene.nodes()) {
                        if (existing.id != added->id &&
                            existing.type == scene::NodeType::CharacterBody3D &&
                            existing.character.follow_camera) {
                            another_follow = true;
                            break;
                        }
                    }
                    added->character.follow_camera = !another_follow;
                }
                ctx.record_undo("Add CharacterBody3D");
            }
        }
        if (ImGui::MenuItem("AudioSource3D")) {
            if (create_with_type(scene::NodeType::AudioSource3D, "AudioSource")) {
                if (scene::SceneNode* added = scene.find_node(ctx.selected_node_id)) {
                    added->transform.position = ctx.spawn_position_ahead(12.0f, 2.0f);
                    scene::Scene::set_node_audio(*added, "assets/audio/beacon_chime.wav");
                    added->audio.spatialized = true;
                    ctx.runtime->sync_audio_source(*added);
                }
                ctx.record_undo("Add AudioSource3D");
            }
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
