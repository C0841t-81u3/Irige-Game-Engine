#pragma once

#include <cstdint>
#include <filesystem>
#include <string_view>

#include "core/arena.hpp"
#include "core/profiler.hpp"
#include "core/timer.hpp"
#include "editor/console_log.hpp"
#include "editor/keymap.hpp"
#include "irige/script_api.h"
#include "rhi/render_pipeline.hpp"
#include "runtime/engine_runtime.hpp"
#include "scene/scene.hpp"

struct GLFWwindow;

namespace irige::editor {

[[nodiscard]] inline bool is_core_scene_node(const scene::Scene& scene, scene::NodeId id) noexcept {
    return id == scene.root_id() ||
           id == scene.camera_node_id() ||
           id == scene.sun_node_id() ||
           id == scene.terrain_node_id() ||
           id == scene.swarm_node_id();
}

/// Shared editor workspace context passed to every `IEditorPanel::draw` invocation.
struct EditorContext {
    GLFWwindow* window{nullptr};
    runtime::EngineRuntime* runtime{nullptr};
    rhi::RenderPipeline* pipeline{nullptr};
    core::LinearArena* frame_arena{nullptr};
    core::FrameTimer* timer{nullptr};
    core::FrameProfiler* profiler{nullptr};
    ConsoleLog* console{nullptr};

    scene::NodeId selected_node_id{scene::kInvalidNodeId};
    bool scene_dirty{false};
    std::uint32_t added_node_counter{1};

    EditorKeymap keymap{EditorKeymap::Blender};
    GizmoOperation gizmo_op{GizmoOperation::Translate};
    GizmoAxisLock gizmo_axis_lock{GizmoAxisLock::None};
    bool gizmo_world_space{false};
    bool gizmo_snap{false};
    bool inspector_visible{true};
    bool viewport_looking{false};
    double frame_dt{0.0};

    void* actions_user_data{nullptr};
    void (*mark_scene_dirty_fn)(void* user) noexcept{nullptr};
    bool (*load_scene_fn)(void* user, const std::filesystem::path& path){nullptr};
    void (*log_message_fn)(void* user, IrigeLogLevel level, const char* msg) noexcept{nullptr};
    void (*refresh_assets_fn)(void* user){nullptr};
    void (*record_undo_fn)(void* user, const char* label) noexcept{nullptr};
    void (*mark_continuous_edit_fn)(void* user, const char* label) noexcept{nullptr};

    void mark_scene_dirty() noexcept {
        if (!scene_dirty) {
            scene_dirty = true;
        }
        if (mark_scene_dirty_fn) {
            mark_scene_dirty_fn(actions_user_data);
        }
    }

    void record_undo(const char* label) const noexcept {
        if (record_undo_fn) {
            record_undo_fn(actions_user_data, label);
        }
    }

    void mark_continuous_edit(const char* label) const noexcept {
        if (mark_continuous_edit_fn) {
            mark_continuous_edit_fn(actions_user_data, label);
        }
    }

    void log_message(IrigeLogLevel level, const char* msg) const noexcept {
        if (log_message_fn) {
            log_message_fn(actions_user_data, level, msg);
        } else if (console && msg) {
            console->push(level, runtime ? runtime->elapsed_time() : 0.0, msg, true);
        }
    }

    bool load_scene(const std::filesystem::path& path) const {
        return load_scene_fn ? load_scene_fn(actions_user_data, path) : false;
    }

    void refresh_assets() const {
        if (refresh_assets_fn) {
            refresh_assets_fn(actions_user_data);
        }
    }

    bool assign_node_model(scene::SceneNode& node, std::string_view raw_path) const {
        if (!pipeline) {
            return false;
        }
        return pipeline->request_node_model_async(node, raw_path, runtime);
    }

    /// Computes a terrain-grounded spawn position `distance` meters ahead of the active camera.
    [[nodiscard]] glm::vec3 spawn_position_ahead(float distance, float y_offset = 0.0f) const noexcept {
        if (!runtime) {
            return glm::vec3{0.0f, y_offset, 0.0f};
        }
        const auto& cam = runtime->camera();
        glm::vec3 fwd = cam.forward();
        fwd.y = 0.0f;
        const float len_sq = glm::dot(fwd, fwd);
        fwd = (len_sq > 1e-4f) ? (fwd / std::sqrt(len_sq)) : glm::vec3{0.0f, 0.0f, -1.0f};
        const glm::vec3 pos_xz = cam.position + fwd * distance;
        return glm::vec3{
            pos_xz.x,
            runtime->sample_terrain_height(pos_xz.x, pos_xz.z) + y_offset,
            pos_xz.z,
        };
    }
};

/// Spawns a new scene node of `type` under `parent_id`, initializes defaults, selects it,
/// marks the scene dirty, logs the event, and records an `UndoStack` step.
scene::NodeId spawn_editor_node(
    EditorContext& ctx,
    scene::NodeType type,
    scene::NodeId parent_id,
    const char* name_prefix,
    const char* undo_label);

/// Base interface implemented by all modular editor workspace panels.
class IEditorPanel {
public:
    virtual ~IEditorPanel() = default;
    virtual void draw(EditorContext& ctx) = 0;
};

}  // namespace irige::editor
