#include "editor/panels/asset_console_panel.hpp"

#include <algorithm>
#include <cstdio>
#include <imgui.h>

#include "editor/theme.hpp"
#include "scene/scene.hpp"

namespace irige::editor {

void AssetConsolePanel::spawn_or_assign_model(EditorContext& ctx, std::string_view raw_path) {
    if (!ctx.runtime) {
        return;
    }
    auto& scene = ctx.runtime->scene();
    if (scene::SceneNode* sel = scene.find_node(ctx.selected_node_id);
        sel && (sel->type == scene::NodeType::MeshInstance ||
                sel->type == scene::NodeType::CharacterBody3D)) {
        if (ctx.assign_node_model(*sel, raw_path)) {
            ctx.mark_scene_dirty();
            ctx.record_undo("Assign Model");
        }
        return;
    }

    const std::string stem = std::filesystem::path(raw_path).stem().string();
    char name_buf[64];
    std::snprintf(name_buf, sizeof(name_buf), "%.*s_%u",
                  static_cast<int>(std::min<std::size_t>(stem.size(), 44)),
                  stem.empty() ? "Mesh" : stem.c_str(),
                  ctx.added_node_counter++);
    const scene::NodeId created = scene.add_node(name_buf, scene::NodeType::MeshInstance, scene.root_id());
    if (created == scene::kInvalidNodeId) {
        ctx.log_message(IRIGE_LOG_WARN, "[Scene] Maximum node capacity reached");
        return;
    }
    if (scene::SceneNode* node = scene.find_node(created)) {
        node->transform.position = ctx.spawn_position_ahead(22.0f);
        node->transform.scale = glm::vec3{2.5f, 2.5f, 2.5f};
        ctx.assign_node_model(*node, raw_path);
        ctx.selected_node_id = created;
        ctx.mark_scene_dirty();
        ctx.record_undo("Spawn Model");
    }
}

void AssetConsolePanel::spawn_or_assign_audio(EditorContext& ctx, std::string_view raw_path) {
    if (!ctx.runtime) {
        return;
    }
    auto& scene = ctx.runtime->scene();
    if (scene::SceneNode* sel = scene.find_node(ctx.selected_node_id);
        sel && sel->type == scene::NodeType::AudioSource3D) {
        scene::Scene::set_node_audio(*sel, raw_path);
        ctx.runtime->sync_audio_source(*sel);
        ctx.mark_scene_dirty();
        ctx.record_undo("Assign Audio");
        return;
    }

    const std::string stem = std::filesystem::path(raw_path).stem().string();
    char name_buf[64];
    std::snprintf(name_buf, sizeof(name_buf), "%.*s_%u",
                  static_cast<int>(std::min<std::size_t>(stem.size(), 44)),
                  stem.empty() ? "Audio" : stem.c_str(),
                  ctx.added_node_counter++);
    const scene::NodeId created = scene.add_node(name_buf, scene::NodeType::AudioSource3D, scene.root_id());
    if (created == scene::kInvalidNodeId) {
        ctx.log_message(IRIGE_LOG_WARN, "[Scene] Maximum node capacity reached");
        return;
    }
    if (scene::SceneNode* node = scene.find_node(created)) {
        node->transform.position = ctx.spawn_position_ahead(14.0f, 2.0f);
        node->audio.spatialized = true;
        scene::Scene::set_node_audio(*node, raw_path);
        ctx.runtime->sync_audio_source(*node);
        ctx.selected_node_id = created;
        ctx.mark_scene_dirty();
        ctx.record_undo("Spawn Audio");
    }
}

void AssetConsolePanel::draw_asset_browser_tab(EditorContext& ctx) {
    if (!ctx.runtime) {
        return;
    }
    auto& scene = ctx.runtime->scene();
    auto& host = ctx.runtime->script_host();
    const auto sim_state = ctx.runtime->simulation_state();

    if (ImGui::Button("..")) {
        if (browser_dir_.has_parent_path() && browser_dir_ != browser_dir_.root_path()) {
            browser_dir_ = browser_dir_.parent_path();
            refresh_assets();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Project")) {
        browser_dir_ = project_root_;
        refresh_assets();
    }
    ImGui::SameLine();
    if (ImGui::Button("Scripts")) {
        const std::filesystem::path scripts_dir = exe_dir_ / "scripts";
        std::error_code ec;
        browser_dir_ = std::filesystem::exists(scripts_dir, ec) ? scripts_dir : (project_root_ / "examples" / "scripts");
        refresh_assets();
    }
    ImGui::SameLine();
    if (ImGui::Button("Models")) {
        const std::filesystem::path models_dir = project_root_ / "assets" / "models";
        const std::filesystem::path exe_models = exe_dir_ / "assets" / "models";
        std::error_code ec;
        browser_dir_ = std::filesystem::exists(models_dir, ec) ? models_dir : exe_models;
        refresh_assets();
    }
    ImGui::SameLine();
    if (ImGui::Button("Audio")) {
        const std::filesystem::path audio_dir = project_root_ / "assets" / "audio";
        const std::filesystem::path exe_audio = exe_dir_ / "assets" / "audio";
        const std::filesystem::path eng_audio = engine_root_ / "assets" / "audio";
        std::error_code ec;
        if (std::filesystem::exists(audio_dir, ec)) {
            browser_dir_ = audio_dir;
        } else if (std::filesystem::exists(exe_audio, ec)) {
            browser_dir_ = exe_audio;
        } else {
            browser_dir_ = eng_audio;
        }
        refresh_assets();
    }
    ImGui::SameLine();
    if (ImGui::Button("Scenes")) {
        const std::filesystem::path proj_scenes = project_root_ / "scenes";
        const std::filesystem::path proj_asset_scenes = project_root_ / "assets" / "scenes";
        const std::filesystem::path eng_scenes = engine_root_ / "assets" / "scenes";
        std::error_code ec;
        if (std::filesystem::exists(proj_scenes, ec)) {
            browser_dir_ = proj_scenes;
        } else if (std::filesystem::exists(proj_asset_scenes, ec)) {
            browser_dir_ = proj_asset_scenes;
        } else {
            browser_dir_ = eng_scenes;
        }
        refresh_assets();
    }
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) {
        refresh_assets();
    }
    ImGui::SameLine();

    const bool has_valid_sel =
        selected_browser_index_ >= 0 &&
        static_cast<std::size_t>(selected_browser_index_) < browser_entries_.size();
    const bool has_selected_lib =
        has_valid_sel && browser_entries_[static_cast<std::size_t>(selected_browser_index_)].is_script_library;
    const bool has_selected_model =
        has_valid_sel && browser_entries_[static_cast<std::size_t>(selected_browser_index_)].is_model_asset;
    const bool has_selected_scene =
        has_valid_sel && browser_entries_[static_cast<std::size_t>(selected_browser_index_)].is_scene_file;
    const bool has_selected_audio =
        has_valid_sel && browser_entries_[static_cast<std::size_t>(selected_browser_index_)].is_audio_file;

    auto attach_script_to_selected = [&](std::string_view script_path) {
        if (scene::SceneNode* target = scene.find_node(ctx.selected_node_id)) {
            scene::Scene::set_node_script(*target, script_path);
            const bool is_sim_active =
                (sim_state == runtime::SimulationState::Playing ||
                 sim_state == runtime::SimulationState::Paused);
            host.sync_node(target->id, target->script_path, target->script_enabled,
                           is_sim_active && target->active, target->active);
            if (sim_state == runtime::SimulationState::Paused) {
                host.pause_all();
            }
            ctx.mark_scene_dirty();
            ctx.record_undo("Attach Script");
        }
    };

    ImGui::BeginDisabled(!has_selected_lib || ctx.selected_node_id == scene::kInvalidNodeId);
    if (ImGui::Button("Attach Script")) {
        const auto& entry = browser_entries_[static_cast<std::size_t>(selected_browser_index_)];
        attach_script_to_selected(entry.full_path);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!has_selected_model);
    if (ImGui::Button("Spawn / Assign Model")) {
        const auto& entry = browser_entries_[static_cast<std::size_t>(selected_browser_index_)];
        spawn_or_assign_model(ctx, entry.full_path);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!has_selected_scene);
    if (ImGui::Button("Open Scene")) {
        const auto& entry = browser_entries_[static_cast<std::size_t>(selected_browser_index_)];
        ctx.load_scene(entry.full_path);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!has_selected_audio);
    if (ImGui::Button("Spawn / Assign Audio")) {
        const auto& entry = browser_entries_[static_cast<std::size_t>(selected_browser_index_)];
        spawn_or_assign_audio(ctx, entry.full_path);
    }
    ImGui::EndDisabled();

    ImGui::TextColored(theme::kTextMuted, "Path: %s", browser_dir_display_);
    ImGui::Separator();

    ImGui::BeginChild("##AssetBrowserList", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
    if (browser_entries_.empty()) {
        ImGui::TextColored(theme::kTextMuted, "(empty directory)");
    }
    for (std::size_t i = 0; i < browser_entries_.size(); ++i) {
        const auto& entry = browser_entries_[i];
        const bool is_sel = (static_cast<int>(i) == selected_browser_index_);

        char row_label[192];
        if (entry.is_directory) {
            std::snprintf(row_label, sizeof(row_label), "[DIR]   %s", entry.name);
        } else if (entry.is_script_library) {
            std::snprintf(row_label, sizeof(row_label), "[LIB]   %s  (%.1f KB)",
                          entry.name, static_cast<double>(entry.size_bytes) / 1024.0);
        } else if (entry.is_model_asset) {
            std::snprintf(row_label, sizeof(row_label), "[GLTF]  %s  (%.1f KB)",
                          entry.name, static_cast<double>(entry.size_bytes) / 1024.0);
        } else if (entry.is_scene_file) {
            std::snprintf(row_label, sizeof(row_label), "[SCENE] %s  (%.1f KB)",
                          entry.name, static_cast<double>(entry.size_bytes) / 1024.0);
        } else if (entry.is_audio_file) {
            std::snprintf(row_label, sizeof(row_label), "[AUDIO] %s  (%.1f KB)",
                          entry.name, static_cast<double>(entry.size_bytes) / 1024.0);
        } else {
            std::snprintf(row_label, sizeof(row_label), "        %s  (%.1f KB)",
                          entry.name, static_cast<double>(entry.size_bytes) / 1024.0);
        }

        const bool pushed_color =
            entry.is_directory || entry.is_script_library || entry.is_model_asset ||
            entry.is_scene_file || entry.is_audio_file;
        if (entry.is_directory) {
            ImGui::PushStyleColor(ImGuiCol_Text, theme::kAccentBlueHover);
        } else if (entry.is_script_library || entry.is_scene_file) {
            ImGui::PushStyleColor(ImGuiCol_Text, theme::kSuccessGreen);
        } else if (entry.is_model_asset) {
            ImGui::PushStyleColor(ImGuiCol_Text, theme::kWarnAmber);
        } else if (entry.is_audio_file) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.86f, 0.56f, 0.84f, 1.0f));
        }

        ImGui::PushID(static_cast<int>(i));
        const bool clicked = ImGui::Selectable(row_label, is_sel, ImGuiSelectableFlags_AllowDoubleClick);
        ImGui::PopID();
        if (pushed_color) {
            ImGui::PopStyleColor();
        }

        if (clicked) {
            selected_browser_index_ = static_cast<int>(i);
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                if (entry.is_directory) {
                    browser_dir_ = std::filesystem::path(entry.full_path);
                    refresh_assets();
                    break;
                } else if (entry.is_script_library && ctx.selected_node_id != scene::kInvalidNodeId) {
                    attach_script_to_selected(entry.full_path);
                } else if (entry.is_model_asset) {
                    spawn_or_assign_model(ctx, entry.full_path);
                } else if (entry.is_scene_file) {
                    ctx.load_scene(entry.full_path);
                    break;
                } else if (entry.is_audio_file) {
                    spawn_or_assign_audio(ctx, entry.full_path);
                }
            }
        }
    }
    ImGui::EndChild();
}

}  // namespace irige::editor
