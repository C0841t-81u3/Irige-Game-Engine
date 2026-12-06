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
    const auto& cam = ctx.runtime->camera();

    if (ImGui::Button("+ Add Node")) {
        ImGui::OpenPopup("AddNodePopup");
    }

    if (ImGui::BeginPopup("AddNodePopup")) {
        const scene::NodeId parent = (ctx.selected_node_id != scene::kInvalidNodeId)
            ? ctx.selected_node_id
            : scene.root_id();

        auto create_with_type = [&](scene::NodeType type, const char* prefix) {
            char name_buf[64];
            std::snprintf(name_buf, sizeof(name_buf), "%s_%u", prefix, ctx.added_node_counter++);
            const scene::NodeId created = scene.add_node(name_buf, type, parent);
            if (created != scene::kInvalidNodeId) {
                ctx.selected_node_id = created;
                ctx.mark_scene_dirty();
                char log_buf[128];
                std::snprintf(log_buf, sizeof(log_buf), "[Scene] Added node '%s'", name_buf);
                ctx.log_message(IRIGE_LOG_INFO, log_buf);
            } else {
                ctx.log_message(IRIGE_LOG_WARN, "[Scene] Maximum node capacity reached");
            }
        };

        if (ImGui::MenuItem("Node3D (Empty)")) {
            create_with_type(scene::NodeType::Empty, "Node3D");
        }
        if (ImGui::MenuItem("Camera3D")) {
            create_with_type(scene::NodeType::Camera, "Camera");
        }
        if (ImGui::MenuItem("DirectionalLight")) {
            create_with_type(scene::NodeType::DirectionalLight, "Light");
        }
        if (ImGui::MenuItem("MeshInstance (glTF)")) {
            create_with_type(scene::NodeType::MeshInstance, "Mesh");
            if (scene::SceneNode* added = scene.find_node(ctx.selected_node_id)) {
                glm::vec3 fwd = cam.forward();
                fwd.y = 0.0f;
                if (glm::dot(fwd, fwd) > 1e-4f) {
                    fwd = glm::normalize(fwd);
                } else {
                    fwd = glm::vec3{0.0f, 0.0f, -1.0f};
                }
                const glm::vec3 pos_xz = cam.position + fwd * 22.0f;
                added->transform.position = glm::vec3{
                    pos_xz.x,
                    ctx.runtime->sample_terrain_height(pos_xz.x, pos_xz.z),
                    pos_xz.z,
                };
                ctx.runtime->mark_colliders_dirty();
            }
        }
        if (ImGui::MenuItem("CharacterBody3D")) {
            create_with_type(scene::NodeType::CharacterBody3D, "Character");
            if (scene::SceneNode* added = scene.find_node(ctx.selected_node_id)) {
                glm::vec3 fwd = cam.forward();
                fwd.y = 0.0f;
                if (glm::dot(fwd, fwd) > 1e-4f) {
                    fwd = glm::normalize(fwd);
                } else {
                    fwd = glm::vec3{0.0f, 0.0f, -1.0f};
                }
                const glm::vec3 pos_xz = cam.position + fwd * 12.0f;
                const float ground_y = ctx.runtime->sample_terrain_height(pos_xz.x, pos_xz.z);
                added->transform.position = glm::vec3{pos_xz.x, ground_y, pos_xz.z};
                added->albedo_tint = glm::vec3{0.22f, 0.70f, 0.92f};
                added->character_state.position[0] = pos_xz.x;
                added->character_state.position[1] = ground_y;
                added->character_state.position[2] = pos_xz.z;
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
            ctx.selected_node_id = scene.root_id();
            ctx.runtime->mark_colliders_dirty();
            ctx.mark_scene_dirty();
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
