#pragma once

#include <glm/glm.hpp>

#include "editor/keymap.hpp"
#include "editor/panels/editor_panel.hpp"

namespace irige::editor {

/// 3D FBO Viewport panel handling viewport resizing, Standard & Blender camera navigation,
/// fixed-timestep simulation stepping, offscreen PBR rendering, raycast picking, `ImGuizmo`
/// transform manipulation with axis locks, `Shift+A` add menu, and smooth `F`/`Numpad .` framing.
class ViewportPanel final : public IEditorPanel {
public:
    void draw(EditorContext& ctx) override;

    void frame_selected_node(EditorContext& ctx) noexcept;
    void snap_view(EditorContext& ctx, BlenderViewPreset preset) noexcept;
    void cancel_focus_animation() noexcept { focus_anim_active_ = false; }
    void reset_interaction() noexcept {
        viewport_looking_ = false;
        mmb_orbiting_ = false;
        mmb_panning_ = false;
        lmb_press_in_viewport_ = false;
        focus_anim_active_ = false;
        gizmo_modified_ = false;
        add_menu_open_requested_ = false;
    }
    [[nodiscard]] bool is_looking() const noexcept { return viewport_looking_; }
    [[nodiscard]] bool is_orbiting() const noexcept { return mmb_orbiting_ || mmb_panning_; }
    [[nodiscard]] const BlenderOrbitCamera& orbit_camera() const noexcept { return orbit_camera_; }
    [[nodiscard]] BlenderOrbitCamera& orbit_camera() noexcept { return orbit_camera_; }

private:
    void draw_gizmo(EditorContext& ctx, const glm::vec2& rect_min, const glm::vec2& img_size);
    void handle_blender_navigation_and_hotkeys(
        EditorContext& ctx,
        bool canvas_hovered,
        bool viewport_hotkey_ready,
        bool gizmo_blocking_nav,
        const glm::vec2& canvas_min,
        const glm::vec2& img_size) noexcept;
    void draw_cursor_add_menu(EditorContext& ctx);
    void draw_gizmo_axis_guide(
        const EditorContext& ctx,
        const glm::mat4& world_mat,
        const glm::mat4& cam_view,
        const glm::mat4& cam_proj,
        const glm::vec2& rect_min,
        const glm::vec2& img_size) const noexcept;
    void draw_viewport_hud(
        const EditorContext& ctx,
        bool playing_follow,
        const glm::vec2& rect_min,
        const glm::vec2& img_size) const noexcept;

    BlenderOrbitCamera orbit_camera_{};
    bool viewport_looking_{false};
    bool mmb_orbiting_{false};
    bool mmb_panning_{false};
    bool lmb_press_in_viewport_{false};
    float lmb_press_x_{0.0f};
    float lmb_press_y_{0.0f};
    bool gizmo_modified_{false};
    const char* gizmo_undo_label_{"Gizmo Transform"};

    bool add_menu_open_requested_{false};
    float add_menu_pos_x_{0.0f};
    float add_menu_pos_y_{0.0f};
    bool initial_focus_applied_{false};

    bool focus_anim_active_{false};
    float focus_elapsed_{0.0f};
    glm::vec3 focus_start_pos_{0.0f};
    glm::vec3 focus_target_pos_{0.0f};
    float focus_start_yaw_{0.0f};
    float focus_target_yaw_{0.0f};
    float focus_start_pitch_{0.0f};
    float focus_target_pitch_{0.0f};
};

}  // namespace irige::editor
