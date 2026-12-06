#pragma once

#include <glm/glm.hpp>

#include "editor/panels/editor_panel.hpp"

namespace irige::editor {

/// 3D FBO Viewport panel handling viewport resizing, free-fly / third-person camera input,
/// fixed-timestep simulation stepping, offscreen PBR rendering, raycast picking, `ImGuizmo`
/// transform manipulation, and smooth `F`-key node framing.
class ViewportPanel final : public IEditorPanel {
public:
    void draw(EditorContext& ctx) override;

    void frame_selected_node(EditorContext& ctx) noexcept;
    void cancel_focus_animation() noexcept { focus_anim_active_ = false; }
    void reset_interaction() noexcept {
        viewport_looking_ = false;
        lmb_press_in_viewport_ = false;
        focus_anim_active_ = false;
        gizmo_modified_ = false;
    }
    [[nodiscard]] bool is_looking() const noexcept { return viewport_looking_; }

private:
    void draw_gizmo(EditorContext& ctx, const glm::vec2& rect_min, const glm::vec2& img_size);

    bool viewport_looking_{false};
    bool lmb_press_in_viewport_{false};
    float lmb_press_x_{0.0f};
    float lmb_press_y_{0.0f};
    bool gizmo_modified_{false};
    const char* gizmo_undo_label_{"Gizmo Transform"};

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
