#include "editor/panels/viewport_panel.hpp"

#include <algorithm>
#include <cstdio>

#include <imgui.h>

#include "editor/theme.hpp"

namespace irige::editor {

namespace {

[[nodiscard]] KeymapInputSnapshot capture_imgui_keymap_input(const ImGuiIO& io) noexcept {
    KeymapInputSnapshot in{};
    in.shift = io.KeyShift ||
               ImGui::IsKeyDown(ImGuiKey_LeftShift) ||
               ImGui::IsKeyDown(ImGuiKey_RightShift);
    in.ctrl = io.KeyCtrl;
    in.alt = io.KeyAlt;
    in.key_w = ImGui::IsKeyPressed(ImGuiKey_W, false);
    in.key_e = ImGui::IsKeyPressed(ImGuiKey_E, false);
    in.key_r = ImGui::IsKeyPressed(ImGuiKey_R, false);
    in.key_g = ImGui::IsKeyPressed(ImGuiKey_G, false);
    in.key_s = ImGui::IsKeyPressed(ImGuiKey_S, false);
    in.key_x = ImGui::IsKeyPressed(ImGuiKey_X, false);
    in.key_y = ImGui::IsKeyPressed(ImGuiKey_Y, false);
    in.key_z = ImGui::IsKeyPressed(ImGuiKey_Z, false);
    in.key_f = ImGui::IsKeyPressed(ImGuiKey_F, false);
    in.key_n = ImGui::IsKeyPressed(ImGuiKey_N, false);
    in.key_a = ImGui::IsKeyPressed(ImGuiKey_A, false);
    in.key_escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    in.key_numpad_1 = ImGui::IsKeyPressed(ImGuiKey_Keypad1, false);
    in.key_numpad_3 = ImGui::IsKeyPressed(ImGuiKey_Keypad3, false);
    in.key_numpad_7 = ImGui::IsKeyPressed(ImGuiKey_Keypad7, false);
    in.key_numpad_dot = ImGui::IsKeyPressed(ImGuiKey_KeypadDecimal, false);
    return in;
}

[[nodiscard]] bool project_world_point(
    const glm::vec3& world_pt,
    const glm::mat4& vp,
    const glm::vec2& rect_min,
    const glm::vec2& img_size,
    ImVec2& out_screen) noexcept {
    const glm::vec4 clip = vp * glm::vec4{world_pt, 1.0f};
    if (clip.w <= 0.05f) {
        return false;
    }
    const glm::vec2 ndc{clip.x / clip.w, clip.y / clip.w};
    out_screen = ImVec2(
        rect_min.x + (ndc.x * 0.5f + 0.5f) * img_size.x,
        rect_min.y + (0.5f - ndc.y * 0.5f) * img_size.y);
    return true;
}

}  // namespace

void ViewportPanel::snap_view(EditorContext& ctx, BlenderViewPreset preset) noexcept {
    if (!ctx.runtime) {
        return;
    }
    focus_anim_active_ = false;
    auto& sc = ctx.runtime->scene();
    auto& cam = ctx.runtime->camera();
    orbit_camera_.snap_view(cam, preset);
    sc.sync_from_camera(cam);
}

void ViewportPanel::handle_blender_navigation_and_hotkeys(
    EditorContext& ctx,
    bool canvas_hovered,
    bool viewport_hotkey_ready,
    bool gizmo_blocking_nav,
    const glm::vec2& canvas_min,
    const glm::vec2& img_size) noexcept {
    const ImGuiIO& io = ImGui::GetIO();
    auto& sc = ctx.runtime->scene();
    auto& cam = ctx.runtime->camera();

    if (ctx.keymap == EditorKeymap::Blender) {
        const bool shift_held =
            io.KeyShift ||
            ImGui::IsKeyDown(ImGuiKey_LeftShift) ||
            ImGui::IsKeyDown(ImGuiKey_RightShift);
        if (canvas_hovered && !viewport_looking_ && !ImGui::IsAnyItemActive() &&
            !gizmo_blocking_nav && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
            focus_anim_active_ = false;
            ImGui::SetWindowFocus();
            if (!orbit_camera_.initialized) {
                orbit_camera_.sync_from_camera(cam);
            }
            mmb_panning_ = shift_held;
            mmb_orbiting_ = !shift_held;
        }
        if (mmb_orbiting_ || mmb_panning_) {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
                mmb_orbiting_ = false;
                mmb_panning_ = false;
            } else {
                mmb_panning_ = shift_held;
                mmb_orbiting_ = !shift_held;
                if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f) {
                    if (mmb_panning_) {
                        orbit_camera_.pan(cam, io.MouseDelta.x, io.MouseDelta.y);
                    } else {
                        orbit_camera_.orbit(cam, io.MouseDelta.x, io.MouseDelta.y);
                    }
                    sc.sync_from_camera(cam);
                }
            }
        }
    } else {
        mmb_orbiting_ = false;
        mmb_panning_ = false;
    }

    if (canvas_hovered && !io.WantTextInput && !gizmo_blocking_nav && io.MouseWheel != 0.0f) {
        if (ctx.keymap == EditorKeymap::Blender) {
            focus_anim_active_ = false;
            orbit_camera_.zoom(cam, io.MouseWheel);
            sc.sync_from_camera(cam);
        } else {
            cam.adjust_fov(io.MouseWheel);
        }
    }

    if (!viewport_hotkey_ready) {
        return;
    }

    const bool is_edit_mode =
        (ctx.runtime->simulation_state() == runtime::SimulationState::Stopped);
    if (!is_edit_mode && ctx.keymap == EditorKeymap::Blender) {
        return;
    }

    const KeymapAction action = resolve_keymap_action(ctx.keymap, capture_imgui_keymap_input(io));
    if (apply_keymap_gizmo_or_ui_action(
            action, ctx.gizmo_op, ctx.gizmo_axis_lock, ctx.inspector_visible)) {
        return;
    }

    switch (action) {
        case KeymapAction::ViewFront:
            snap_view(ctx, BlenderViewPreset::Front);
            break;
        case KeymapAction::ViewRight:
            snap_view(ctx, BlenderViewPreset::Right);
            break;
        case KeymapAction::ViewTop:
            snap_view(ctx, BlenderViewPreset::Top);
            break;
        case KeymapAction::FrameSelected:
            frame_selected_node(ctx);
            break;
        case KeymapAction::OpenAddMenu: {
            const bool mouse_inside =
                ImGui::IsMousePosValid(&io.MousePos) &&
                io.MousePos.x >= canvas_min.x &&
                io.MousePos.x <= canvas_min.x + img_size.x &&
                io.MousePos.y >= canvas_min.y &&
                io.MousePos.y <= canvas_min.y + img_size.y;
            add_menu_pos_x_ = mouse_inside ? io.MousePos.x : (canvas_min.x + img_size.x * 0.5f);
            add_menu_pos_y_ = mouse_inside ? io.MousePos.y : (canvas_min.y + img_size.y * 0.5f);
            add_menu_open_requested_ = true;
            break;
        }
        default:
            break;
    }
}

void ViewportPanel::draw_cursor_add_menu(EditorContext& ctx) {
    if (add_menu_open_requested_) {
        ImGui::SetNextWindowPos(ImVec2(add_menu_pos_x_, add_menu_pos_y_), ImGuiCond_Appearing);
        ImGui::OpenPopup("##BlenderCursorAddMenu");
        add_menu_open_requested_ = false;
    }

    if (!ImGui::BeginPopup("##BlenderCursorAddMenu")) {
        return;
    }

    ImGui::TextColored(theme::kAccentBlueHover, "Add Node (Shift+A)");
    ImGui::Separator();

    const scene::NodeId root_id = ctx.runtime ? ctx.runtime->scene().root_id() : scene::kInvalidNodeId;
    if (ImGui::MenuItem("Node3D")) {
        (void)spawn_editor_node(ctx, scene::NodeType::Empty, root_id, "Node3D", "Add Node3D");
    }
    if (ImGui::MenuItem("MeshInstance")) {
        (void)spawn_editor_node(ctx, scene::NodeType::MeshInstance, root_id, "MeshInstance", "Add MeshInstance");
    }
    if (ImGui::MenuItem("CharacterBody3D")) {
        (void)spawn_editor_node(
            ctx, scene::NodeType::CharacterBody3D, root_id, "CharacterBody3D", "Add CharacterBody3D");
    }
    if (ImGui::MenuItem("AudioSource3D")) {
        (void)spawn_editor_node(
            ctx, scene::NodeType::AudioSource3D, root_id, "AudioSource3D", "Add AudioSource3D");
    }
    if (ImGui::MenuItem("SunLight")) {
        (void)spawn_editor_node(
            ctx, scene::NodeType::DirectionalLight, root_id, "SunLight", "Add SunLight");
    }

    ImGui::EndPopup();
}

void ViewportPanel::draw_gizmo_axis_guide(
    const EditorContext& ctx,
    const glm::mat4& world_mat,
    const glm::mat4& cam_view,
    const glm::mat4& cam_proj,
    const glm::vec2& rect_min,
    const glm::vec2& img_size) const noexcept {
    glm::vec3 axis_dir{0.0f};
    ImU32 line_col = IM_COL32(235, 82, 82, 210);
    if (ctx.gizmo_axis_lock == GizmoAxisLock::X) {
        axis_dir = glm::vec3{1.0f, 0.0f, 0.0f};
        line_col = IM_COL32(235, 82, 82, 210);
    } else if (ctx.gizmo_axis_lock == GizmoAxisLock::Y) {
        axis_dir = glm::vec3{0.0f, 1.0f, 0.0f};
        line_col = IM_COL32(92, 204, 112, 210);
    } else if (ctx.gizmo_axis_lock == GizmoAxisLock::Z) {
        axis_dir = glm::vec3{0.0f, 0.0f, 1.0f};
        line_col = IM_COL32(84, 156, 238, 210);
    } else {
        return;
    }

    if (!ctx.gizmo_world_space && ctx.gizmo_op != GizmoOperation::Scale) {
        const glm::mat3 rot(world_mat);
        const int idx = (ctx.gizmo_axis_lock == GizmoAxisLock::X) ? 0
                      : (ctx.gizmo_axis_lock == GizmoAxisLock::Y ? 1 : 2);
        const glm::vec3 local_col = rot[idx];
        const float len = glm::length(local_col);
        if (len > 1e-4f) {
            axis_dir = local_col / len;
        }
    }

    const glm::vec3 origin{world_mat[3]};
    const glm::mat4 vp = cam_proj * cam_view;
    ImVec2 p0{};
    ImVec2 p1{};
    if (project_world_point(origin - axis_dir * 45.0f, vp, rect_min, img_size, p0) &&
        project_world_point(origin + axis_dir * 45.0f, vp, rect_min, img_size, p1)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(
            ImVec2(rect_min.x, rect_min.y),
            ImVec2(rect_min.x + img_size.x, rect_min.y + img_size.y),
            true);
        dl->AddLine(p0, p1, line_col, 1.75f);
        dl->PopClipRect();
    }
}

void ViewportPanel::draw_viewport_hud(
    const EditorContext& ctx,
    bool playing_follow,
    const glm::vec2& rect_min,
    const glm::vec2& img_size) const noexcept {
    if (img_size.x < 120.0f || img_size.y < 80.0f) {
        return;
    }
    const char* hint = nullptr;
    if (playing_follow) {
        hint = "Play Mode (Third-Person)  |  WASD: Move  |  Shift: Sprint  |  Space: Jump  |  RMB: Orbit  |  Wheel: Zoom";
    } else if (viewport_looking_) {
        hint = "Looking (RMB)  |  WASD / Q / E Fly  |  Shift: Sprint";
    } else if (mmb_panning_) {
        hint = "Panning (Shift+MMB)";
    } else if (mmb_orbiting_) {
        hint = "Orbiting (MMB)  |  Shift: Pan  |  Wheel: Zoom";
    } else if (ctx.keymap == EditorKeymap::Blender) {
        hint = "MMB: Orbit  |  Shift+MMB: Pan  |  Wheel: Zoom  |  G/R/S + X/Y/Z  |  Shift+A: Add  |  N: Inspector";
    } else {
        hint = "RMB + WASD/Q/E: Fly  |  LMB: Pick  |  W/E/R: Gizmo  |  F: Frame";
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 text_sz = ImGui::CalcTextSize(hint);
    const ImVec2 badge_min(rect_min.x + 10.0f, rect_min.y + 10.0f);
    const ImVec2 badge_max(badge_min.x + text_sz.x + 16.0f, badge_min.y + text_sz.y + 10.0f);
    dl->AddRectFilled(badge_min, badge_max, IM_COL32(18, 22, 28, 175), 4.0f);
    dl->AddText(ImVec2(badge_min.x + 8.0f, badge_min.y + 5.0f), IM_COL32(218, 226, 238, 230), hint);

    if (!playing_follow && ctx.keymap == EditorKeymap::Blender &&
        ctx.runtime && ctx.runtime->simulation_state() == runtime::SimulationState::Stopped) {
        const char* op_str = (ctx.gizmo_op == GizmoOperation::Translate) ? "Grab [G]"
                           : (ctx.gizmo_op == GizmoOperation::Rotate ? "Rotate [R]" : "Scale [S]");
        const char* axis_str = gizmo_axis_lock_label(ctx.gizmo_axis_lock);
        const char* snap_str = ctx.gizmo_snap ? "ON" : "OFF";
        char status_buf[96];
        std::snprintf(status_buf, sizeof(status_buf),
                      "%s  |  Axis: %s  |  Snap: %s  |  Numpad 1/3/7/.",
                      op_str, axis_str, snap_str);

        ImU32 axis_col = IM_COL32(206, 218, 234, 235);
        if (ctx.gizmo_axis_lock == GizmoAxisLock::X) {
            axis_col = IM_COL32(242, 108, 108, 245);
        } else if (ctx.gizmo_axis_lock == GizmoAxisLock::Y) {
            axis_col = IM_COL32(114, 222, 134, 245);
        } else if (ctx.gizmo_axis_lock == GizmoAxisLock::Z) {
            axis_col = IM_COL32(108, 176, 248, 245);
        }

        const ImVec2 st_sz = ImGui::CalcTextSize(status_buf);
        const ImVec2 st_min(rect_min.x + 10.0f, badge_max.y + 6.0f);
        const ImVec2 st_max(
            std::min(rect_min.x + img_size.x - 10.0f, st_min.x + st_sz.x + 16.0f),
            st_min.y + st_sz.y + 8.0f);
        dl->AddRectFilled(st_min, st_max, IM_COL32(18, 22, 28, 185), 4.0f);
        dl->AddText(ImVec2(st_min.x + 8.0f, st_min.y + 4.0f), axis_col, status_buf);
    }
}

}  // namespace irige::editor
