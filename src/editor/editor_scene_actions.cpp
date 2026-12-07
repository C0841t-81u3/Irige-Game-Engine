#include "editor/editor_app.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

namespace irige::editor {

namespace {

void copy_cstr(char* dst, std::size_t cap, std::string_view src) noexcept {
    if (cap == 0) {
        return;
    }
    const std::size_t n = std::min(src.size(), cap - 1u);
    if (n > 0) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

}  // namespace

void EditorApp::select_default_node_after_load() noexcept {
    const auto& sc = runtime_.scene();
    if (sc.sample_pillar_node_id() != scene::kInvalidNodeId) {
        ctx_.selected_node_id = sc.sample_pillar_node_id();
    } else if (sc.terrain_node_id() != scene::kInvalidNodeId) {
        ctx_.selected_node_id = sc.terrain_node_id();
    } else {
        ctx_.selected_node_id = sc.root_id();
    }
}

bool EditorApp::new_scene() {
    viewport_panel_.cancel_focus_animation();
    if (!runtime_.new_scene()) {
        return false;
    }
    select_default_node_after_load();
    viewport_panel_.orbit_camera().sync_from_camera(runtime_.camera());
    current_scene_path_.clear();
    clear_scene_dirty();
    reset_undo_baseline();
    return true;
}

bool EditorApp::save_scene(const std::filesystem::path& path) {
    if (path.empty()) {
        log_message(IRIGE_LOG_ERROR, "[Scene] Cannot save to empty scene path");
        return false;
    }
    commit_pending_undo();
    const std::filesystem::path resolved = path.is_absolute() ? path : (project_root_ / path);
    if (!runtime_.save_scene(resolved)) {
        return false;
    }
    current_scene_path_ = resolved;
    clear_scene_dirty();
    asset_console_panel_.refresh_assets();
    return true;
}

bool EditorApp::load_scene(const std::filesystem::path& path) {
    if (path.empty()) {
        log_message(IRIGE_LOG_ERROR, "[Scene] Empty scene load path");
        return false;
    }
    viewport_panel_.reset_interaction();

    std::error_code ec;
    std::filesystem::path resolved = path;
    if (!resolved.is_absolute()) {
        const std::string found = runtime_.resolve_asset_file(path.string());
        resolved = std::filesystem::exists(found, ec) ? std::filesystem::path(found) : (project_root_ / path);
    }
    if (!runtime_.load_scene(resolved)) {
        return false;
    }
    select_default_node_after_load();
    viewport_panel_.orbit_camera().sync_from_camera(runtime_.camera());
    current_scene_path_ = resolved;
    clear_scene_dirty();
    reset_undo_baseline();
    if (imgui_initialized_) {
        asset_console_panel_.refresh_assets();
    }
    return true;
}

bool EditorApp::try_load_project_main_scene() {
    if (active_project_.main_scene.empty()) {
        return false;
    }
    std::error_code ec;
    const std::filesystem::path candidate = project_root_ / active_project_.main_scene;
    const std::string resolved = runtime_.resolve_asset_file(active_project_.main_scene);
    const std::filesystem::path target = std::filesystem::exists(candidate, ec)
        ? candidate
        : std::filesystem::path(resolved);
    return std::filesystem::exists(target, ec) && load_scene(target);
}

bool EditorApp::switch_project(const ProjectManifest& project) {
    if (runtime_.simulation_state() != runtime::SimulationState::Stopped) {
        stop_play_mode();
    }
    active_project_ = project;
    project_root_ = project.root_dir.empty() ? engine_root_ : project.root_dir;
    runtime_.set_project_paths(project_root_, exe_dir_, engine_root_);
    pipeline_.set_project_paths(project_root_, exe_dir_, engine_root_);
    pipeline_.clear_model_cache();

    if (!try_load_project_main_scene()) {
        new_scene();
    }
    asset_console_panel_.set_project_root(project_root_);
    blender_bridge_.configure(project_root_);
    export_dir_buf_[0] = '\0';
    has_export_result_ = false;
    update_window_title();

    char msg[256];
    std::snprintf(msg, sizeof(msg), "[Project] Switched to '%s'", active_project_.name.c_str());
    log_message(IRIGE_LOG_INFO, msg);
    return true;
}

void EditorApp::update_window_title() noexcept {
    if (!window_) {
        return;
    }
    const std::string scene_label = current_scene_path_.empty()
        ? std::string("Untitled.irige")
        : current_scene_path_.filename().string();
    char title_buf[256];
    std::snprintf(title_buf, sizeof(title_buf), "Irige Game Engine | %s - %s%s",
                  active_project_.name.empty() ? "Project" : active_project_.name.c_str(),
                  scene_label.c_str(),
                  ctx_.scene_dirty ? "*" : "");
    if (std::strcmp(title_buf, last_window_title_) != 0) {
        copy_cstr(last_window_title_, sizeof(last_window_title_), title_buf);
        glfwSetWindowTitle(window_, last_window_title_);
    }
}

void EditorApp::mark_scene_dirty() noexcept {
    if (!ctx_.scene_dirty) {
        ctx_.scene_dirty = true;
        update_window_title();
    }
}

void EditorApp::clear_scene_dirty() noexcept {
    ctx_.scene_dirty = false;
    update_window_title();
}

void EditorApp::open_scene_dialog() {
    scene_dialog_.open_load(current_scene_path_, project_root_, engine_root_);
}

void EditorApp::open_export_dialog() {
    if (export_dir_buf_[0] == '\0') {
        const std::filesystem::path default_dir = project_root_ / "export";
        copy_cstr(export_dir_buf_, sizeof(export_dir_buf_), default_dir.string());
    }
    has_export_result_ = false;
    last_export_result_ = {};
    export_modal_request_ = true;
}

void EditorApp::save_scene_current_or_prompt() {
    if (!current_scene_path_.empty()) {
        save_scene(current_scene_path_);
    } else {
        scene_dialog_.open_save_as(current_scene_path_, project_root_);
    }
}

void EditorApp::reset_undo_baseline() noexcept {
    has_pending_undo_ = false;
    pending_undo_label_[0] = '\0';
    undo_stack_.reset_from_scene(
        runtime_.scene(),
        runtime_.camera(),
        ctx_.selected_node_id,
        ctx_.added_node_counter);
}

void EditorApp::record_undo(const char* label) noexcept {
    if (runtime_.simulation_state() != SimulationState::Stopped) {
        return;
    }
    has_pending_undo_ = false;
    pending_undo_label_[0] = '\0';
    const std::string_view safe_label = (label && *label) ? std::string_view(label) : std::string_view("Edit");
    undo_stack_.push_from_scene(
        runtime_.scene(),
        runtime_.camera(),
        ctx_.selected_node_id,
        ctx_.added_node_counter,
        safe_label);
}

void EditorApp::mark_continuous_edit(const char* label) noexcept {
    if (runtime_.simulation_state() != SimulationState::Stopped) {
        return;
    }
    has_pending_undo_ = true;
    const std::string_view safe_label = (label && *label) ? std::string_view(label) : std::string_view("Edit");
    copy_cstr(pending_undo_label_, sizeof(pending_undo_label_), safe_label);
}

void EditorApp::commit_pending_undo() noexcept {
    if (!has_pending_undo_) {
        return;
    }
    has_pending_undo_ = false;
    if (runtime_.simulation_state() != SimulationState::Stopped) {
        return;
    }
    undo_stack_.push_from_scene(
        runtime_.scene(),
        runtime_.camera(),
        ctx_.selected_node_id,
        ctx_.added_node_counter,
        pending_undo_label_);
    pending_undo_label_[0] = '\0';
}

bool EditorApp::undo() {
    if (runtime_.simulation_state() != SimulationState::Stopped || !undo_stack_.can_undo()) {
        return false;
    }
    has_pending_undo_ = false;
    pending_undo_label_[0] = '\0';

    scene::NodeId restored_sel = scene::kInvalidNodeId;
    std::uint32_t restored_counter = ctx_.added_node_counter;
    const scene::SceneSnapshot* prev = undo_stack_.undo(
        runtime_.scene(), runtime_.camera(), restored_sel, restored_counter);
    if (!prev) {
        return false;
    }
    ctx_.selected_node_id = restored_sel;
    ctx_.added_node_counter = restored_counter;
    runtime_.sync_after_snapshot_restore(*prev);
    mark_scene_dirty();
    return true;
}

bool EditorApp::redo() {
    if (runtime_.simulation_state() != SimulationState::Stopped || !undo_stack_.can_redo()) {
        return false;
    }
    has_pending_undo_ = false;
    pending_undo_label_[0] = '\0';

    scene::NodeId restored_sel = scene::kInvalidNodeId;
    std::uint32_t restored_counter = ctx_.added_node_counter;
    const scene::SceneSnapshot* prev = undo_stack_.redo(
        runtime_.scene(), runtime_.camera(), restored_sel, restored_counter);
    if (!prev) {
        return false;
    }
    ctx_.selected_node_id = restored_sel;
    ctx_.added_node_counter = restored_counter;
    runtime_.sync_after_snapshot_restore(*prev);
    mark_scene_dirty();
    return true;
}

ExportResult EditorApp::export_game(const std::filesystem::path& output_dir) {
    ExportRequest req{};
    req.project = active_project_;
    if (req.project.root_dir.empty()) {
        req.project.root_dir = project_root_;
    }
    req.output_dir = output_dir;
    req.exe_dir = exe_dir_;
    req.engine_root = engine_root_;
    req.active_scene = &runtime_.scene();
    req.active_camera = &runtime_.camera();

    ExportResult res = GameExporter::export_project(req);
    last_export_result_ = res;
    has_export_result_ = true;

    char msg[512];
    if (res.success) {
        std::snprintf(msg, sizeof(msg),
                      "[Export] Packaged %zu files (%.2f MB) -> '%s'",
                      res.files_copied,
                      static_cast<double>(res.total_bytes) / (1024.0 * 1024.0),
                      res.runtime_binary.string().c_str());
        log_message(IRIGE_LOG_INFO, msg);
    } else {
        std::snprintf(msg, sizeof(msg), "[Export] Failed: %s", res.error_message.c_str());
        log_message(IRIGE_LOG_ERROR, msg);
    }
    return res;
}

scene::NodeId spawn_editor_node(
    EditorContext& ctx,
    scene::NodeType type,
    scene::NodeId parent_id,
    const char* name_prefix,
    const char* undo_label) {
    if (!ctx.runtime) {
        return scene::kInvalidNodeId;
    }
    auto& sc = ctx.runtime->scene();
    const char* safe_prefix = (name_prefix && *name_prefix) ? name_prefix : "Node3D";
    char name_buf[64];
    std::snprintf(name_buf, sizeof(name_buf), "%s_%u", safe_prefix, ctx.added_node_counter++);

    const scene::NodeId created = sc.add_node(name_buf, type, parent_id);
    if (created == scene::kInvalidNodeId) {
        ctx.log_message(IRIGE_LOG_WARN, "[Scene] Maximum node capacity reached");
        return scene::kInvalidNodeId;
    }

    if (scene::SceneNode* added = sc.find_node(created)) {
        if (type == scene::NodeType::MeshInstance) {
            added->transform.position = ctx.spawn_position_ahead(22.0f);
            ctx.runtime->mark_colliders_dirty();
        } else if (type == scene::NodeType::DirectionalLight) {
            added->transform.position = ctx.spawn_position_ahead(14.0f, 12.0f);
        } else if (type == scene::NodeType::CharacterBody3D) {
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
            for (const auto& existing : sc.nodes()) {
                if (existing.id != added->id &&
                    existing.type == scene::NodeType::CharacterBody3D &&
                    existing.character.follow_camera) {
                    another_follow = true;
                    break;
                }
            }
            added->character.follow_camera = !another_follow;
        } else if (type == scene::NodeType::AudioSource3D) {
            added->transform.position = ctx.spawn_position_ahead(12.0f, 2.0f);
            scene::Scene::set_node_audio(*added, "assets/audio/beacon_chime.wav");
            added->audio.spatialized = true;
            ctx.runtime->sync_audio_source(*added);
        }
    }

    ctx.selected_node_id = created;
    ctx.mark_scene_dirty();
    char log_buf[128];
    std::snprintf(log_buf, sizeof(log_buf), "[Scene] Added node '%s'", name_buf);
    ctx.log_message(IRIGE_LOG_INFO, log_buf);
    ctx.record_undo((undo_label && *undo_label) ? undo_label : "Add Node");
    return created;
}

}  // namespace irige::editor
