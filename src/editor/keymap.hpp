#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>

#include "scene/camera.hpp"

namespace irige::editor {

/// Editor viewport interaction keymap preset.
enum class EditorKeymap : std::uint8_t {
    Standard = 0,
    Blender,
};

[[nodiscard]] inline const char* editor_keymap_name(EditorKeymap keymap) noexcept {
    return (keymap == EditorKeymap::Blender) ? "Blender" : "Standard";
}

/// Active viewport gizmo transform operation.
enum class GizmoOperation : std::uint8_t {
    Translate = 0,
    Rotate,
    Scale,
};

/// Optional single-axis gizmo constraint (`X` / `Y` / `Z` in Blender keymap mode).
enum class GizmoAxisLock : std::uint8_t {
    None = 0,
    X,
    Y,
    Z,
};

[[nodiscard]] inline const char* gizmo_axis_lock_label(GizmoAxisLock lock) noexcept {
    switch (lock) {
        case GizmoAxisLock::None: return "Free";
        case GizmoAxisLock::X:    return "X";
        case GizmoAxisLock::Y:    return "Y";
        case GizmoAxisLock::Z:    return "Z";
    }
    return "Free";
}

[[nodiscard]] inline GizmoAxisLock toggle_axis_lock(
    GizmoAxisLock current,
    GizmoAxisLock requested) noexcept {
    return (current == requested) ? GizmoAxisLock::None : requested;
}

/// Canonical Blender Numpad orthographic-direction view presets (Y-up right-handed).
enum class BlenderViewPreset : std::uint8_t {
    Front = 0,  // Numpad 1: looking from +Z toward -Z
    Right,      // Numpad 3: looking from +X toward -X
    Top,        // Numpad 7: looking from +Y down toward -Y
};

/// Logical action dispatched by `resolve_keymap_action` from viewport key events.
enum class KeymapAction : std::uint8_t {
    None = 0,
    GizmoTranslate,
    GizmoRotate,
    GizmoScale,
    ToggleAxisX,
    ToggleAxisY,
    ToggleAxisZ,
    ClearAxisLock,
    ViewFront,
    ViewRight,
    ViewTop,
    FrameSelected,
    ToggleInspector,
    OpenAddMenu,
};

/// Pure key-event snapshot decoupled from ImGui/GLFW for deterministic unit testing.
struct KeymapInputSnapshot {
    bool shift{false};
    bool ctrl{false};
    bool alt{false};
    bool key_w{false};
    bool key_e{false};
    bool key_r{false};
    bool key_g{false};
    bool key_s{false};
    bool key_x{false};
    bool key_y{false};
    bool key_z{false};
    bool key_f{false};
    bool key_n{false};
    bool key_a{false};
    bool key_escape{false};
    bool key_numpad_1{false};
    bool key_numpad_3{false};
    bool key_numpad_7{false};
    bool key_numpad_dot{false};
};

/// Resolves a single-frame key press snapshot into a high-level editor viewport action.
[[nodiscard]] inline KeymapAction resolve_keymap_action(
    EditorKeymap keymap,
    const KeymapInputSnapshot& in) noexcept {
    if (in.ctrl || in.alt) {
        return KeymapAction::None;
    }

    if (keymap == EditorKeymap::Standard) {
        if (in.shift) {
            return KeymapAction::None;
        }
        if (in.key_w) return KeymapAction::GizmoTranslate;
        if (in.key_e) return KeymapAction::GizmoRotate;
        if (in.key_r) return KeymapAction::GizmoScale;
        if (in.key_f) return KeymapAction::FrameSelected;
        return KeymapAction::None;
    }

    // Blender keymap mode
    if (in.shift) {
        if (in.key_a) return KeymapAction::OpenAddMenu;
        return KeymapAction::None;
    }

    if (in.key_g) return KeymapAction::GizmoTranslate;
    if (in.key_r) return KeymapAction::GizmoRotate;
    if (in.key_s) return KeymapAction::GizmoScale;
    if (in.key_x) return KeymapAction::ToggleAxisX;
    if (in.key_y) return KeymapAction::ToggleAxisY;
    if (in.key_z) return KeymapAction::ToggleAxisZ;
    if (in.key_escape) return KeymapAction::ClearAxisLock;
    if (in.key_numpad_1) return KeymapAction::ViewFront;
    if (in.key_numpad_3) return KeymapAction::ViewRight;
    if (in.key_numpad_7) return KeymapAction::ViewTop;
    if (in.key_numpad_dot || in.key_f) return KeymapAction::FrameSelected;
    if (in.key_n) return KeymapAction::ToggleInspector;
    return KeymapAction::None;
}

/// Applies `action` to editor gizmo/inspector state and returns true if handled.
inline bool apply_keymap_gizmo_or_ui_action(
    KeymapAction action,
    GizmoOperation& gizmo_op,
    GizmoAxisLock& axis_lock,
    bool& inspector_visible) noexcept {
    switch (action) {
        case KeymapAction::GizmoTranslate:
            gizmo_op = GizmoOperation::Translate;
            axis_lock = GizmoAxisLock::None;
            return true;
        case KeymapAction::GizmoRotate:
            gizmo_op = GizmoOperation::Rotate;
            axis_lock = GizmoAxisLock::None;
            return true;
        case KeymapAction::GizmoScale:
            gizmo_op = GizmoOperation::Scale;
            axis_lock = GizmoAxisLock::None;
            return true;
        case KeymapAction::ToggleAxisX:
            axis_lock = toggle_axis_lock(axis_lock, GizmoAxisLock::X);
            return true;
        case KeymapAction::ToggleAxisY:
            axis_lock = toggle_axis_lock(axis_lock, GizmoAxisLock::Y);
            return true;
        case KeymapAction::ToggleAxisZ:
            axis_lock = toggle_axis_lock(axis_lock, GizmoAxisLock::Z);
            return true;
        case KeymapAction::ClearAxisLock:
            axis_lock = GizmoAxisLock::None;
            return true;
        case KeymapAction::ToggleInspector:
            inspector_visible = !inspector_visible;
            return true;
        default:
            return false;
    }
}

/// Smooth pivot-centered Blender orbit/pan/zoom camera controller synchronized with `scene::Camera`.
struct BlenderOrbitCamera {
    static constexpr float kMinDistance = 1.5f;
    static constexpr float kMaxDistance = 450.0f;

    glm::vec3 pivot{0.0f, 12.0f, 24.0f};
    float distance{70.0f};
    bool initialized{false};

    void sync_from_camera(const scene::Camera& cam) noexcept {
        distance = std::clamp(distance, kMinDistance, kMaxDistance);
        pivot = cam.position + cam.forward() * distance;
        initialized = true;
    }

    void set_target(const glm::vec3& target_pivot, float target_distance) noexcept {
        pivot = target_pivot;
        distance = std::clamp(target_distance, kMinDistance, kMaxDistance);
        initialized = true;
    }

    void apply_to_camera(scene::Camera& cam) const noexcept {
        cam.position = pivot - cam.forward() * distance;
    }

    void orbit(scene::Camera& cam, float delta_x, float delta_y, float sensitivity = 0.25f) noexcept {
        if (!initialized) {
            sync_from_camera(cam);
        }
        cam.yaw_deg += delta_x * sensitivity;
        cam.pitch_deg = std::clamp(cam.pitch_deg - delta_y * sensitivity, -85.0f, 85.0f);
        apply_to_camera(cam);
    }

    void pan(scene::Camera& cam, float delta_x, float delta_y) noexcept {
        if (!initialized) {
            sync_from_camera(cam);
        }
        const glm::vec3 right_vec = cam.right();
        const glm::vec3 up_vec = glm::normalize(glm::cross(right_vec, cam.forward()));
        const float pan_scale = std::max(distance, 1.0f) * 0.0022f;
        pivot += (-right_vec * delta_x + up_vec * delta_y) * pan_scale;
        apply_to_camera(cam);
    }

    void zoom(scene::Camera& cam, float scroll_y) noexcept {
        if (!initialized) {
            sync_from_camera(cam);
        }
        const float zoom_factor = std::pow(0.88f, scroll_y);
        distance = std::clamp(distance * zoom_factor, kMinDistance, kMaxDistance);
        apply_to_camera(cam);
    }

    void snap_view(scene::Camera& cam, BlenderViewPreset preset) noexcept {
        if (!initialized) {
            sync_from_camera(cam);
        }
        switch (preset) {
            case BlenderViewPreset::Front:
                cam.yaw_deg = -90.0f;
                cam.pitch_deg = 0.0f;
                break;
            case BlenderViewPreset::Right:
                cam.yaw_deg = 180.0f;
                cam.pitch_deg = 0.0f;
                break;
            case BlenderViewPreset::Top:
                cam.yaw_deg = -90.0f;
                cam.pitch_deg = -85.0f;
                break;
        }
        apply_to_camera(cam);
    }
};

}  // namespace irige::editor
