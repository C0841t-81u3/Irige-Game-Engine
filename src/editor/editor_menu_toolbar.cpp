#include "editor/editor_app.hpp"

#include <algorithm>
#include <cstdio>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "editor/theme.hpp"

namespace irige::editor {

namespace {

constexpr float kToolbarHeight = 44.0f;

bool toolbar_toggle_button(
    const char* label,
    bool highlighted,
    const ImVec4& active_col,
    const ImVec4& hover_col) {
    if (highlighted) {
        ImGui::PushStyleColor(ImGuiCol_Button, active_col);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hover_col);
    }
    const bool pressed = ImGui::Button(label);
    if (highlighted) {
        ImGui::PopStyleColor(2);
    }
    return pressed;
}

}  // namespace

void EditorApp::draw_export_modal() {
    if (export_modal_request_) {
        ImGui::OpenPopup("Export Game");
        export_modal_request_ = false;
    }
    if (!ImGui::BeginPopupModal("Export Game", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }

    ImGui::Text("Project: %s", active_project_.name.empty() ? "Irige Project" : active_project_.name.c_str());
    ImGui::TextColored(
        theme::kTextMuted,
        "Main Scene: %s",
        active_project_.main_scene.empty() ? "assets/scenes/default.irige" : active_project_.main_scene.c_str());
    ImGui::Separator();

    ImGui::SetNextItemWidth(420.0f);
    ImGui::InputText("Output Directory", export_dir_buf_, sizeof(export_dir_buf_));

    if (has_export_result_) {
        if (last_export_result_.success) {
            ImGui::TextColored(
                theme::kSuccessGreen,
                "Exported %zu files (%.2f MB) successfully.",
                last_export_result_.files_copied,
                static_cast<double>(last_export_result_.total_bytes) / (1024.0 * 1024.0));
        } else {
            ImGui::TextColored(theme::kErrorRed, "%s", last_export_result_.error_message.c_str());
        }
    }

    ImGui::Separator();
    if (ImGui::Button("Export", ImVec2(120.0f, 0.0f))) {
        (void)export_game(std::filesystem::path(export_dir_buf_));
    }
    ImGui::SameLine();
    if (ImGui::Button("Close", ImVec2(120.0f, 0.0f))) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void EditorApp::build_default_dock_layout(unsigned int dockspace_id, float width, float height) {
    const ImGuiID root = static_cast<ImGuiID>(dockspace_id);
    ImGui::DockBuilderRemoveNode(root);
    ImGui::DockBuilderAddNode(root, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(root, ImVec2(width, height));

    ImGuiID dock_main = root;
    ImGuiID dock_left = 0;
    ImGuiID dock_right = 0;
    ImGuiID dock_bottom = 0;

    ImGui::DockBuilderSplitNode(dock_main, ImGuiDir_Left, 0.20f, &dock_left, &dock_main);
    ImGui::DockBuilderSplitNode(dock_main, ImGuiDir_Right, 0.26f, &dock_right, &dock_main);
    ImGui::DockBuilderSplitNode(dock_main, ImGuiDir_Down, 0.27f, &dock_bottom, &dock_main);

    ImGui::DockBuilderDockWindow("Scene Tree", dock_left);
    ImGui::DockBuilderDockWindow("3D Viewport", dock_main);
    ImGui::DockBuilderDockWindow("Inspector", dock_right);
    ImGui::DockBuilderDockWindow("Assets & Console", dock_bottom);
    ImGui::DockBuilderFinish(root);
}

void EditorApp::draw_main_menu_bar() {
    if (!ImGui::BeginMainMenuBar()) {
        return;
    }
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("New Scene")) {
            new_scene();
        }
        if (ImGui::MenuItem("Open Scene...", "Ctrl+O")) {
            open_scene_dialog();
        }
        if (ImGui::MenuItem("Save Scene", "Ctrl+S")) {
            save_scene_current_or_prompt();
        }
        if (ImGui::MenuItem("Save Scene As...")) {
            scene_dialog_.open_save_as(current_scene_path_, project_root_);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Quit", "Ctrl+Q") && window_) {
            glfwSetWindowShouldClose(window_, GLFW_TRUE);
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        const bool stopped = (runtime_.simulation_state() == SimulationState::Stopped);
        const char* u_lbl = undo_stack_.undo_label();
        const char* r_lbl = undo_stack_.redo_label();
        char undo_item[96];
        char redo_item[96];
        if (stopped && undo_stack_.can_undo() && u_lbl && *u_lbl) {
            std::snprintf(undo_item, sizeof(undo_item), "Undo %s", u_lbl);
        } else {
            std::snprintf(undo_item, sizeof(undo_item), "Undo");
        }
        if (stopped && undo_stack_.can_redo() && r_lbl && *r_lbl) {
            std::snprintf(redo_item, sizeof(redo_item), "Redo %s", r_lbl);
        } else {
            std::snprintf(redo_item, sizeof(redo_item), "Redo");
        }

        ImGui::BeginDisabled(!stopped || !undo_stack_.can_undo());
        if (ImGui::MenuItem(undo_item, "Ctrl+Z")) {
            undo();
        }
        ImGui::EndDisabled();

        ImGui::BeginDisabled(!stopped || !undo_stack_.can_redo());
        if (ImGui::MenuItem(redo_item, "Ctrl+Y")) {
            redo();
        }
        ImGui::EndDisabled();

        ImGui::Separator();
        if (ImGui::BeginMenu("Keymap")) {
            if (ImGui::MenuItem(
                    "Blender (G/R/S + MMB Orbit)",
                    nullptr,
                    ctx_.keymap == EditorKeymap::Blender)) {
                set_keymap(EditorKeymap::Blender);
            }
            if (ImGui::MenuItem(
                    "Standard (W/E/R + RMB Fly)",
                    nullptr,
                    ctx_.keymap == EditorKeymap::Standard)) {
                set_keymap(EditorKeymap::Standard);
            }
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Inspector Panel", "N", &ctx_.inspector_visible)) {
        }
        bool bridge_watch = blender_bridge_.is_watching();
        if (ImGui::MenuItem("Blender Live Bridge", nullptr, &bridge_watch)) {
            blender_bridge_.set_watching(bridge_watch);
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Project")) {
        if (ImGui::MenuItem("Project Manager...")) {
            project_manager_.refresh_recent();
            project_manager_open_ = true;
        }
        if (ImGui::MenuItem("Export Game...")) {
            open_export_dialog();
        }
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
}

void EditorApp::draw_dockspace() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 dock_pos(vp->WorkPos.x, vp->WorkPos.y + kToolbarHeight);
    const ImVec2 dock_size(vp->WorkSize.x, std::max(1.0f, vp->WorkSize.y - kToolbarHeight));

    ImGui::SetNextWindowPos(dock_pos);
    ImGui::SetNextWindowSize(dock_size);
    ImGui::SetNextWindowViewport(vp->ID);

    constexpr ImGuiWindowFlags host_flags =
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::Begin("##IrigeDockspaceHost", nullptr, host_flags);
    ImGui::PopStyleVar(3);

    const ImGuiID dockspace_id = ImGui::GetID("IrigeEditorDockSpace");
    if (!layout_initialized_ && dock_size.x > 100.0f && dock_size.y > 100.0f) {
        layout_initialized_ = true;
        const bool missing_bottom_panel =
            (ImGui::FindWindowSettingsByID(ImHashStr("Assets & Console")) == nullptr);
        if (!ini_existed_on_startup_ || missing_bottom_panel || ImGui::DockBuilderGetNode(dockspace_id) == nullptr) {
            build_default_dock_layout(dockspace_id, dock_size.x, dock_size.y);
        }
    }
    ImGui::DockSpace(dockspace_id, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_None);
    ImGui::End();
}

void EditorApp::draw_top_toolbar(const core::LinearArena& frame_arena, const core::FrameTimer& timer) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x, kToolbarHeight));
    ImGui::SetNextWindowViewport(vp->ID);

    constexpr ImGuiWindowFlags tb_flags =
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 7.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.094f, 0.110f, 0.137f, 1.0f));
    ImGui::Begin("##IrigeTopToolbar", nullptr, tb_flags);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);

    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(theme::kAccentBlueHover, "IRIGE");
    ImGui::SameLine(0.0f, 14.0f);

    const auto sim_state = runtime_.simulation_state();
    const bool is_playing = (sim_state == SimulationState::Playing);
    const bool is_paused = (sim_state == SimulationState::Paused);
    const bool is_stopped = (sim_state == SimulationState::Stopped);

    if (toolbar_toggle_button(is_playing ? "Playing" : "Play", is_playing,
                              ImVec4(0.18f, 0.48f, 0.30f, 1.0f), ImVec4(0.22f, 0.56f, 0.36f, 1.0f))) {
        enter_play_mode();
    }
    ImGui::SameLine();

    ImGui::BeginDisabled(is_stopped);
    if (toolbar_toggle_button(is_paused ? "Resume" : "Pause", is_paused,
                              ImVec4(0.62f, 0.45f, 0.15f, 1.0f), ImVec4(0.72f, 0.52f, 0.18f, 1.0f))) {
        toggle_pause_mode();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();

    ImGui::BeginDisabled(is_stopped);
    if (ImGui::Button("Stop")) {
        stop_play_mode();
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0.0f, 16.0f);

    if (ImGui::Button("Reload Scripts")) {
        reload_scripts();
    }
    ImGui::SameLine();

    const bool wireframe = pipeline_.is_wireframe();
    if (toolbar_toggle_button(wireframe ? "Wireframe" : "Shaded", wireframe,
                              theme::kAccentBlueActive, theme::kAccentBlue)) {
        set_wireframe(!wireframe);
    }
    ImGui::SameLine(0.0f, 14.0f);

    auto gizmo_btn = [&](const char* label, GizmoOperation op) {
        if (toolbar_toggle_button(label, ctx_.gizmo_op == op, theme::kAccentBlueActive, theme::kAccentBlue)) {
            set_gizmo_operation(op);
        }
        ImGui::SameLine();
    };
    const bool is_blender = (ctx_.keymap == EditorKeymap::Blender);
    gizmo_btn(is_blender ? "Move [G]###GizmoMove" : "Move [W]###GizmoMove", GizmoOperation::Translate);
    gizmo_btn(is_blender ? "Rotate [R]###GizmoRotate" : "Rotate [E]###GizmoRotate", GizmoOperation::Rotate);
    gizmo_btn(is_blender ? "Scale [S]###GizmoScale" : "Scale [R]###GizmoScale", GizmoOperation::Scale);

    if (ImGui::Button(ctx_.gizmo_world_space ? "World###SpaceToggle" : "Local###SpaceToggle")) {
        ctx_.gizmo_world_space = !ctx_.gizmo_world_space;
    }
    ImGui::SameLine();

    if (toolbar_toggle_button("Snap", ctx_.gizmo_snap, theme::kAccentBlueActive, theme::kAccentBlue)) {
        ctx_.gizmo_snap = !ctx_.gizmo_snap;
    }
    ImGui::SameLine();

    if (toolbar_toggle_button(
            is_blender ? "Keymap: Blender###KeymapToggle" : "Keymap: Standard###KeymapToggle",
            is_blender,
            theme::kAccentBlueActive,
            theme::kAccentBlue)) {
        set_keymap(is_blender ? EditorKeymap::Standard : EditorKeymap::Blender);
    }
    ImGui::SameLine();

    const bool bridge_watching = blender_bridge_.is_watching();
    if (toolbar_toggle_button(
            bridge_watching ? "Bridge: Watching###BridgeToggle" : "Bridge: Off###BridgeToggle",
            bridge_watching,
            ImVec4(0.18f, 0.48f, 0.30f, 1.0f),
            ImVec4(0.22f, 0.56f, 0.36f, 1.0f))) {
        blender_bridge_.set_watching(!bridge_watching);
    }

    const auto stats = pipeline_.last_stats();
    char pill_buf[192];
    std::snprintf(pill_buf, sizeof(pill_buf),
                  "%.0f FPS  |  %.2f ms  |  Draws: %u  |  %u / %u Entities  |  Arena: %zu B",
                  timer.smoothed_fps(), timer.smoothed_ms(), stats.draw_calls,
                  stats.visible_entities, runtime_.last_total_entities(), frame_arena.used_bytes());

    const ImGuiStyle& style = ImGui::GetStyle();
    const float pill_w = ImGui::CalcTextSize(pill_buf).x + style.FramePadding.x * 2.0f;
    const float right_x = ImGui::GetWindowWidth() - pill_w - style.WindowPadding.x;
    if (right_x > ImGui::GetCursorPosX() + 12.0f) {
        ImGui::SameLine(right_x);
        toolbar_toggle_button(pill_buf, true, ImVec4(0.137f, 0.165f, 0.212f, 1.0f),
                              ImVec4(0.137f, 0.165f, 0.212f, 1.0f));
    }
    ImGui::End();
}

}  // namespace irige::editor
