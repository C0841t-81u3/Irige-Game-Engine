#include "editor/panels/viewport_panel.hpp"

#include <algorithm>
#include <cmath>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <glm/gtc/type_ptr.hpp>
#include <imgui.h>
#include <ImGuizmo.h>

#include "scene/picking.hpp"

namespace irige::editor {

namespace {

[[nodiscard]] ImGuizmo::OPERATION resolve_imguizmo_operation(
    GizmoOperation op,
    GizmoAxisLock axis_lock,
    EditorKeymap keymap) noexcept {
    const GizmoAxisLock effective_lock =
        (keymap == EditorKeymap::Blender) ? axis_lock : GizmoAxisLock::None;
    switch (op) {
        case GizmoOperation::Translate:
            switch (effective_lock) {
                case GizmoAxisLock::X: return ImGuizmo::TRANSLATE_X;
                case GizmoAxisLock::Y: return ImGuizmo::TRANSLATE_Y;
                case GizmoAxisLock::Z: return ImGuizmo::TRANSLATE_Z;
                case GizmoAxisLock::None:
                default: return ImGuizmo::TRANSLATE;
            }
        case GizmoOperation::Rotate:
            switch (effective_lock) {
                case GizmoAxisLock::X: return ImGuizmo::ROTATE_X;
                case GizmoAxisLock::Y: return ImGuizmo::ROTATE_Y;
                case GizmoAxisLock::Z: return ImGuizmo::ROTATE_Z;
                case GizmoAxisLock::None:
                default: return ImGuizmo::ROTATE;
            }
        case GizmoOperation::Scale:
            switch (effective_lock) {
                case GizmoAxisLock::X: return ImGuizmo::SCALE_X;
                case GizmoAxisLock::Y: return ImGuizmo::SCALE_Y;
                case GizmoAxisLock::Z: return ImGuizmo::SCALE_Z;
                case GizmoAxisLock::None:
                default: return ImGuizmo::SCALE;
            }
    }
    return ImGuizmo::TRANSLATE;
}

}  // namespace

void ViewportPanel::frame_selected_node(EditorContext& ctx) noexcept {
    if (!ctx.runtime) {
        return;
    }
    auto& sc = ctx.runtime->scene();
    auto& camera = ctx.runtime->camera();

    const scene::NodeId target_id = (ctx.selected_node_id != scene::kInvalidNodeId)
        ? ctx.selected_node_id
        : sc.root_id();
    const scene::SceneNode* target = sc.find_node(target_id);
    if (!target || target_id == sc.camera_node_id()) {
        return;
    }

    glm::vec3 center{0.0f};
    float radius = 10.0f;
    scene::compute_node_focus_bounds(
        sc, target_id, &runtime::EngineRuntime::lookup_bounds_cb, ctx.runtime, center, radius);

    const float half_fov_tan = std::max(0.15f, std::tan(glm::radians(camera.fov_deg * 0.5f)));
    const float dist = std::clamp((radius * 1.45f) / half_fov_tan, 5.0f, 160.0f);

    glm::vec3 view_dir = camera.forward();
    if (view_dir.y > -0.15f) {
        view_dir.y = -0.35f;
        view_dir = glm::normalize(view_dir);
    }

    glm::vec3 dest_pos = center - view_dir * dist;
    if (camera.clamp_to_terrain) {
        const float min_y = ctx.runtime->sample_terrain_height(dest_pos.x, dest_pos.z) + 2.5f;
        if (dest_pos.y < min_y) {
            dest_pos.y = min_y;
        }
    }

    const glm::vec3 to_target = glm::normalize(center - dest_pos);
    const float target_pitch = std::clamp(
        glm::degrees(std::asin(std::clamp(to_target.y, -1.0f, 1.0f))),
        -85.0f,
        85.0f);
    const float target_yaw = glm::degrees(std::atan2(to_target.z, to_target.x));

    orbit_camera_.set_target(center, glm::length(center - dest_pos));

    focus_start_pos_ = camera.position;
    focus_target_pos_ = dest_pos;
    focus_start_yaw_ = camera.yaw_deg;
    focus_target_yaw_ = target_yaw;
    while (focus_target_yaw_ - focus_start_yaw_ > 180.0f) {
        focus_target_yaw_ -= 360.0f;
    }
    while (focus_target_yaw_ - focus_start_yaw_ < -180.0f) {
        focus_target_yaw_ += 360.0f;
    }
    focus_start_pitch_ = camera.pitch_deg;
    focus_target_pitch_ = target_pitch;
    focus_elapsed_ = 0.0f;
    focus_anim_active_ = true;
}

void ViewportPanel::draw_gizmo(EditorContext& ctx, const glm::vec2& rect_min, const glm::vec2& img_size) {
    auto& sc = ctx.runtime->scene();
    const auto& camera = ctx.runtime->camera();
    const auto& fbo = ctx.pipeline->viewport_framebuffer();

    if (!fbo.is_valid() ||
        ctx.runtime->simulation_state() != runtime::SimulationState::Stopped ||
        viewport_looking_ ||
        mmb_orbiting_ ||
        mmb_panning_ ||
        ctx.selected_node_id == scene::kInvalidNodeId ||
        ctx.selected_node_id == sc.root_id() ||
        ctx.selected_node_id == sc.camera_node_id()) {
        gizmo_modified_ = false;
        return;
    }

    scene::SceneNode* sel_node = sc.find_node(ctx.selected_node_id);
    if (!sel_node) {
        gizmo_modified_ = false;
        return;
    }

    glm::mat4 world_mat = sc.world_matrix(sel_node->id);
    const glm::vec3 obj_pos{world_mat[3]};
    if (glm::length(obj_pos - camera.position) <= 0.25f) {
        return;
    }

    const float vp_aspect = static_cast<float>(fbo.width()) /
                            static_cast<float>(std::max(1, fbo.height()));
    const glm::mat4 cam_view = camera.view_matrix();
    const glm::mat4 cam_proj = camera.projection_matrix(vp_aspect);

    if (ctx.keymap == EditorKeymap::Blender && ctx.gizmo_axis_lock != GizmoAxisLock::None) {
        draw_gizmo_axis_guide(ctx, world_mat, cam_view, cam_proj, rect_min, img_size);
    }

    ImGuizmo::SetOrthographic(false);
    ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());
    ImGuizmo::SetRect(rect_min.x, rect_min.y, img_size.x, img_size.y);

    float snap_vals[3]{1.0f, 1.0f, 1.0f};
    if (ctx.gizmo_op == GizmoOperation::Rotate) {
        snap_vals[0] = 15.0f;
        snap_vals[1] = 15.0f;
        snap_vals[2] = 15.0f;
    } else if (ctx.gizmo_op == GizmoOperation::Scale) {
        snap_vals[0] = 0.25f;
        snap_vals[1] = 0.25f;
        snap_vals[2] = 0.25f;
    }
    const ImGuizmo::OPERATION gz_op = resolve_imguizmo_operation(
        ctx.gizmo_op, ctx.gizmo_axis_lock, ctx.keymap);
    const ImGuizmo::MODE gz_mode = (ctx.gizmo_op == GizmoOperation::Scale)
        ? ImGuizmo::LOCAL
        : (ctx.gizmo_world_space ? ImGuizmo::WORLD : ImGuizmo::LOCAL);

    if (ImGuizmo::Manipulate(
            glm::value_ptr(cam_view),
            glm::value_ptr(cam_proj),
            gz_op,
            gz_mode,
            glm::value_ptr(world_mat),
            nullptr,
            ctx.gizmo_snap ? snap_vals : nullptr)) {
        const glm::mat4 parent_world = (sel_node->parent_id != scene::kInvalidNodeId)
            ? sc.world_matrix(sel_node->parent_id)
            : glm::mat4{1.0f};
        const float pdet = glm::determinant(parent_world);
        const glm::mat4 local_mat = (std::abs(pdet) > 1e-6f)
            ? (glm::inverse(parent_world) * world_mat)
            : world_mat;
        const scene::Transform decomp = scene::Transform::from_matrix(local_mat);
        if (ctx.gizmo_op == GizmoOperation::Translate) {
            sel_node->transform.position = decomp.position;
        } else if (ctx.gizmo_op == GizmoOperation::Rotate) {
            sel_node->transform.rotation_deg = decomp.rotation_deg;
        } else {
            sel_node->transform.scale = glm::max(decomp.scale, glm::vec3{0.01f});
        }
        if (sel_node->id == sc.sun_node_id()) {
            sc.sync_to_sun_from_node();
        }
        if (sel_node->type == scene::NodeType::MeshInstance) {
            ctx.runtime->mark_colliders_dirty();
        } else if (sel_node->type == scene::NodeType::CharacterBody3D) {
            sel_node->character_state.position[0] = sel_node->transform.position.x;
            sel_node->character_state.position[1] = sel_node->transform.position.y;
            sel_node->character_state.position[2] = sel_node->transform.position.z;
        }
        ctx.mark_scene_dirty();
        gizmo_modified_ = true;
        gizmo_undo_label_ = (ctx.gizmo_op == GizmoOperation::Translate)
            ? "Gizmo Translate"
            : ((ctx.gizmo_op == GizmoOperation::Rotate) ? "Gizmo Rotate" : "Gizmo Scale");
    }
    if (gizmo_modified_ && !ImGuizmo::IsUsing()) {
        ctx.record_undo(gizmo_undo_label_);
        gizmo_modified_ = false;
    }
}

void ViewportPanel::draw(EditorContext& ctx) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    const bool vp_open = ImGui::Begin("3D Viewport");
    ImGui::PopStyleVar();

    if (!ctx.runtime || !ctx.pipeline || !ctx.timer || !ctx.frame_arena) {
        ImGui::End();
        return;
    }

    auto& rt = *ctx.runtime;
    auto& sc = rt.scene();
    auto& camera = rt.camera();
    const bool is_playing = (rt.simulation_state() == runtime::SimulationState::Playing);

    if (!vp_open) {
        viewport_looking_ = false;
        mmb_orbiting_ = false;
        mmb_panning_ = false;
        ctx.viewport_looking = false;
        lmb_press_in_viewport_ = false;
        focus_anim_active_ = false;
        ctx.pipeline->reset_last_stats(rt.ecs_world() ? irige_ecs_count(rt.ecs_world()) : 0u);
        runtime::RuntimeControlInput empty_ctrl{};
        rt.step(*ctx.timer, empty_ctrl, ctx.profiler);
        ImGui::End();
        return;
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 img_size(std::max(1.0f, avail.x), std::max(1.0f, avail.y));
    const ImVec2 canvas_min = ImGui::GetCursorScreenPos();
    const ImVec2 canvas_max(canvas_min.x + img_size.x, canvas_min.y + img_size.y);

    const ImGuiIO& io = ImGui::GetIO();
    const int target_w = std::max(1, static_cast<int>(avail.x * io.DisplayFramebufferScale.x + 0.5f));
    const int target_h = std::max(1, static_cast<int>(avail.y * io.DisplayFramebufferScale.y + 0.5f));
    ctx.pipeline->resize_viewport(target_w, target_h);

    if (!initial_focus_applied_) {
        initial_focus_applied_ = true;
        ImGui::SetWindowFocus();
    }

    const bool vp_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    const bool vp_hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows);
    const bool canvas_hovered = vp_hovered && ImGui::IsMouseHoveringRect(canvas_min, canvas_max);
    const bool gizmo_blocking_nav = ImGuizmo::IsOver() || ImGuizmo::IsUsing();

    if (canvas_hovered && !ImGui::IsAnyItemActive() && !gizmo_blocking_nav &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        viewport_looking_ = true;
        mmb_orbiting_ = false;
        mmb_panning_ = false;
        focus_anim_active_ = false;
        ImGui::SetWindowFocus();
    }
    if (viewport_looking_ && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
        viewport_looking_ = false;
    }
    ctx.viewport_looking = viewport_looking_;

    if (focus_anim_active_) {
        focus_elapsed_ += static_cast<float>(ctx.frame_dt);
        constexpr float kFocusDuration = 0.22f;
        const float raw_t = std::clamp(focus_elapsed_ / kFocusDuration, 0.0f, 1.0f);
        const float smooth_t = raw_t * raw_t * (3.0f - 2.0f * raw_t);
        camera.position = glm::mix(focus_start_pos_, focus_target_pos_, smooth_t);
        camera.yaw_deg = focus_start_yaw_ + (focus_target_yaw_ - focus_start_yaw_) * smooth_t;
        camera.pitch_deg = focus_start_pitch_ + (focus_target_pitch_ - focus_start_pitch_) * smooth_t;
        sc.sync_from_camera(camera);
        if (raw_t >= 1.0f) {
            focus_anim_active_ = false;
        }
    }

    const bool playing_follow = (is_playing && rt.is_follow_camera_active());
    bool follow_orbit_moved = false;

    if (viewport_looking_) {
        const ImVec2 delta = io.MouseDelta;
        if (delta.x != 0.0f || delta.y != 0.0f) {
            if (playing_follow) {
                rt.orbit_follow_camera(delta.x * camera.mouse_sensitivity, delta.y * camera.mouse_sensitivity);
                follow_orbit_moved = true;
            } else {
                camera.rotate(delta.x, delta.y);
                sc.sync_from_camera(camera);
                orbit_camera_.sync_from_camera(camera);
            }
        }
    }

    if (playing_follow && canvas_hovered && !io.WantTextInput && !gizmo_blocking_nav && io.MouseWheel != 0.0f) {
        if (scene::SceneNode* follow = rt.find_follow_character()) {
            follow->character.arm_length = std::clamp(
                follow->character.arm_length - io.MouseWheel * 0.6f,
                2.0f,
                18.0f);
            follow_orbit_moved = true;
        }
    }

    if (playing_follow && ctx.window && !io.WantTextInput && !ImGui::IsAnyItemActive() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
        const float fwd = (glfwGetKey(ctx.window, GLFW_KEY_W) == GLFW_PRESS ? 1.0f : 0.0f)
                        - (glfwGetKey(ctx.window, GLFW_KEY_S) == GLFW_PRESS ? 1.0f : 0.0f);
        const float right = (glfwGetKey(ctx.window, GLFW_KEY_D) == GLFW_PRESS ? 1.0f : 0.0f)
                          - (glfwGetKey(ctx.window, GLFW_KEY_A) == GLFW_PRESS ? 1.0f : 0.0f);
        const bool sprint = (glfwGetKey(ctx.window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS);
        const bool jump = ImGui::IsKeyPressed(ImGuiKey_Space, false);
        rt.set_play_character_input(fwd, right, sprint, jump);
    } else if (playing_follow) {
        rt.set_play_character_input(0.0f, 0.0f, false, false);
    }

    const bool viewport_hotkey_ready =
        !playing_follow &&
        (vp_focused || canvas_hovered) &&
        !viewport_looking_ &&
        !mmb_orbiting_ &&
        !mmb_panning_ &&
        !ImGui::IsMouseDown(ImGuiMouseButton_Right) &&
        !io.WantTextInput &&
        !io.KeyCtrl &&
        !io.KeyAlt &&
        !ImGui::IsAnyItemActive() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);

    if (!playing_follow) {
        handle_blender_navigation_and_hotkeys(
            ctx,
            canvas_hovered,
            viewport_hotkey_ready,
            gizmo_blocking_nav,
            glm::vec2{canvas_min.x, canvas_min.y},
            glm::vec2{img_size.x, img_size.y});
    }

    const bool allow_camera_controls =
        !playing_follow &&
        viewport_looking_ &&
        !io.WantTextInput &&
        !ImGui::IsAnyItemActive() &&
        !ImGuizmo::IsUsing();

    runtime::RuntimeControlInput ctrl{};
    ctrl.allow_fly_camera = allow_camera_controls && (ctx.window != nullptr);
    if (ctrl.allow_fly_camera) {
        ctrl.fly_forward = (glfwGetKey(ctx.window, GLFW_KEY_W) == GLFW_PRESS ? 1.0f : 0.0f)
                         - (glfwGetKey(ctx.window, GLFW_KEY_S) == GLFW_PRESS ? 1.0f : 0.0f);
        ctrl.fly_right   = (glfwGetKey(ctx.window, GLFW_KEY_D) == GLFW_PRESS ? 1.0f : 0.0f)
                         - (glfwGetKey(ctx.window, GLFW_KEY_A) == GLFW_PRESS ? 1.0f : 0.0f);
        ctrl.fly_up      = (glfwGetKey(ctx.window, GLFW_KEY_E) == GLFW_PRESS ? 1.0f : 0.0f)
                         - (glfwGetKey(ctx.window, GLFW_KEY_Q) == GLFW_PRESS ? 1.0f : 0.0f);
        ctrl.fly_sprint  = (glfwGetKey(ctx.window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS);
        ctrl.sun_azimuth_delta_dir =
            (glfwGetKey(ctx.window, GLFW_KEY_RIGHT) == GLFW_PRESS ? 1.0f : 0.0f)
          - (glfwGetKey(ctx.window, GLFW_KEY_LEFT) == GLFW_PRESS ? 1.0f : 0.0f);
    }

    rt.step(*ctx.timer, ctrl, ctx.profiler);
    if (ctrl.allow_fly_camera &&
        (ctrl.fly_forward != 0.0f || ctrl.fly_right != 0.0f || ctrl.fly_up != 0.0f)) {
        orbit_camera_.sync_from_camera(camera);
    }

    if (follow_orbit_moved && rt.simulation_state() == runtime::SimulationState::Playing &&
        rt.is_follow_camera_active()) {
        if (const scene::SceneNode* follow = rt.find_follow_character()) {
            rt.update_follow_camera_transform(*follow, 0.0f, false);
            sc.sync_from_camera(camera);
        }
    }

    const auto stats = ctx.pipeline->render_frame(rt, *ctx.frame_arena, ctx.profiler);
    rt.set_last_total_entities(stats.total_entities);

    const auto& fbo = ctx.pipeline->viewport_framebuffer();
    if (fbo.is_valid()) {
        ImGui::Image(
            ImTextureRef(static_cast<ImTextureID>(fbo.display_texture())),
            img_size,
            ImVec2(0.0f, 1.0f),
            ImVec2(1.0f, 0.0f));
    }

    const ImVec2 rect_min = fbo.is_valid() ? ImGui::GetItemRectMin() : canvas_min;
    draw_gizmo(ctx, glm::vec2{rect_min.x, rect_min.y}, glm::vec2{img_size.x, img_size.y});

    const bool allow_pick = !viewport_looking_ && !mmb_orbiting_ && !mmb_panning_ &&
                            !ImGuizmo::IsOver() && !ImGuizmo::IsUsing();
    if (allow_pick && canvas_hovered && !ImGui::IsAnyItemActive() &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        lmb_press_in_viewport_ = true;
        lmb_press_x_ = io.MousePos.x;
        lmb_press_y_ = io.MousePos.y;
    }
    if (lmb_press_in_viewport_) {
        const float dx = io.MousePos.x - lmb_press_x_;
        const float dy = io.MousePos.y - lmb_press_y_;
        if (dx * dx + dy * dy > 25.0f || !allow_pick) {
            lmb_press_in_viewport_ = false;
        } else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            if (canvas_hovered && allow_pick) {
                const scene::NodeId picked = rt.pick_viewport_point(
                    glm::vec2{io.MousePos.x, io.MousePos.y},
                    glm::vec2{rect_min.x, rect_min.y},
                    glm::vec2{img_size.x, img_size.y});
                if (picked != scene::kInvalidNodeId) {
                    ctx.selected_node_id = picked;
                }
            }
            lmb_press_in_viewport_ = false;
        }
    }

    draw_cursor_add_menu(ctx);
    draw_viewport_hud(
        ctx, playing_follow, glm::vec2{rect_min.x, rect_min.y}, glm::vec2{img_size.x, img_size.y});

    ImGui::End();
}

}  // namespace irige::editor
