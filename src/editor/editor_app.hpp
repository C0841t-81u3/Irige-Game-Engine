#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "core/arena.hpp"
#include "core/profiler.hpp"
#include "core/timer.hpp"
#include "editor/blender_bridge_service.hpp"
#include "editor/console_log.hpp"
#include "editor/game_exporter.hpp"
#include "editor/keymap.hpp"
#include "editor/panels/asset_console_panel.hpp"
#include "editor/panels/editor_panel.hpp"
#include "editor/panels/inspector_panel.hpp"
#include "editor/panels/scene_tree_panel.hpp"
#include "editor/panels/viewport_panel.hpp"
#include "editor/project_manager.hpp"
#include "editor/scene_file_dialog.hpp"
#include "editor/undo_stack.hpp"
#include "irige/c_api.h"
#include "irige/script_api.h"
#include "rhi/render_pipeline.hpp"
#include "runtime/engine_runtime.hpp"
#include "scene/camera.hpp"
#include "scene/picking.hpp"
#include "scene/scene.hpp"

struct GLFWwindow;

namespace irige::editor {

using SimulationState = runtime::SimulationState;

/// Lean Editor coordinator wiring window events, menu bar, toolbar, dockspace,
/// `ProjectManager`, `EngineRuntime`, `RenderPipeline`, `FrameProfiler`, and `IEditorPanel` panels.
class EditorApp {
public:
    EditorApp() = default;
    ~EditorApp();

    EditorApp(const EditorApp&) = delete;
    EditorApp& operator=(const EditorApp&) = delete;

    bool init(
        GLFWwindow* window,
        rhi::IRenderer* renderer,
        rhi::QualityPreset initial_quality,
        const std::filesystem::path& exe_dir,
        const std::filesystem::path& engine_root,
        bool persist_layout = true,
        const ProjectManifest* initial_project = nullptr,
        const std::filesystem::path& history_file = ProjectManager::default_recent_file_path(),
        bool force_null_audio = false);

    void shutdown() noexcept;

    void tick_and_render(core::LinearArena& frame_arena, core::FrameTimer& timer);

    void enter_play_mode();
    void toggle_pause_mode();
    void stop_play_mode();
    void reload_scripts();
    void set_wireframe(bool enabled) noexcept;
    void respawn_swarm();

    bool new_scene();
    bool save_scene(const std::filesystem::path& path);
    bool load_scene(const std::filesystem::path& path);
    bool switch_project(const ProjectManifest& project);
    void frame_selected_node() noexcept;

    // Stage 10 Undo/Redo & Standalone Export API
    void record_undo(const char* label) noexcept;
    void mark_continuous_edit(const char* label) noexcept;
    bool undo();
    bool redo();
    [[nodiscard]] bool can_undo() const noexcept {
        return runtime_.simulation_state() == SimulationState::Stopped && undo_stack_.can_undo();
    }
    [[nodiscard]] bool can_redo() const noexcept {
        return runtime_.simulation_state() == SimulationState::Stopped && undo_stack_.can_redo();
    }
    [[nodiscard]] const UndoStack& undo_stack() const noexcept { return undo_stack_; }
    [[nodiscard]] ExportResult export_game(const std::filesystem::path& output_dir);

    void set_gizmo_operation(GizmoOperation op) noexcept {
        ctx_.gizmo_op = op;
        ctx_.gizmo_axis_lock = GizmoAxisLock::None;
    }
    [[nodiscard]] GizmoOperation gizmo_operation() const noexcept { return ctx_.gizmo_op; }
    void set_gizmo_axis_lock(GizmoAxisLock lock) noexcept { ctx_.gizmo_axis_lock = lock; }
    [[nodiscard]] GizmoAxisLock gizmo_axis_lock() const noexcept { return ctx_.gizmo_axis_lock; }
    void set_keymap(EditorKeymap keymap) noexcept {
        ctx_.keymap = keymap;
        if (keymap != EditorKeymap::Blender) {
            ctx_.gizmo_axis_lock = GizmoAxisLock::None;
        }
    }
    [[nodiscard]] EditorKeymap keymap() const noexcept { return ctx_.keymap; }
    void set_inspector_visible(bool visible) noexcept { ctx_.inspector_visible = visible; }
    [[nodiscard]] bool is_inspector_visible() const noexcept { return ctx_.inspector_visible; }
    void set_gizmo_world_space(bool world) noexcept { ctx_.gizmo_world_space = world; }
    [[nodiscard]] bool gizmo_world_space() const noexcept { return ctx_.gizmo_world_space; }
    void set_gizmo_snap(bool snap) noexcept { ctx_.gizmo_snap = snap; }
    [[nodiscard]] bool gizmo_snap() const noexcept { return ctx_.gizmo_snap; }

    void sync_physics_colliders() noexcept { runtime_.sync_physics_colliders(); }
    void set_character_test_input(float forward, float right, bool sprint, bool jump) noexcept {
        runtime_.set_character_test_input(forward, right, sprint, jump);
    }
    [[nodiscard]] bool is_follow_camera_active() const noexcept { return runtime_.is_follow_camera_active(); }
    [[nodiscard]] IrigePhysicsWorld* physics_world() noexcept { return runtime_.physics_world(); }
    [[nodiscard]] const IrigePhysicsWorld* physics_world() const noexcept { return runtime_.physics_world(); }

    [[nodiscard]] scene::LocalBounds lookup_node_bounds(const scene::SceneNode& node) const noexcept {
        return pipeline_.lookup_node_bounds(node);
    }
    [[nodiscard]] scene::NodeId pick_viewport_point(
        glm::vec2 point_px,
        glm::vec2 rect_min_px,
        glm::vec2 rect_size_px) const noexcept {
        return runtime_.pick_viewport_point(point_px, rect_min_px, rect_size_px);
    }

    [[nodiscard]] bool is_wireframe() const noexcept { return pipeline_.is_wireframe(); }
    [[nodiscard]] bool scene_dirty() const noexcept { return ctx_.scene_dirty; }
    [[nodiscard]] const std::filesystem::path& current_scene_path() const noexcept { return current_scene_path_; }
    [[nodiscard]] const ProjectManifest& active_project() const noexcept { return active_project_; }
    [[nodiscard]] scene::Scene& scene() noexcept { return runtime_.scene(); }
    [[nodiscard]] const scene::Scene& scene() const noexcept { return runtime_.scene(); }
    [[nodiscard]] scene::Camera& camera() noexcept { return runtime_.camera(); }
    [[nodiscard]] const scene::Camera& camera() const noexcept { return runtime_.camera(); }
    [[nodiscard]] ConsoleLog& console() noexcept { return console_; }
    [[nodiscard]] const rhi::Framebuffer& viewport_framebuffer() const noexcept {
        return pipeline_.viewport_framebuffer();
    }
    [[nodiscard]] const rhi::ShadowPass& shadow_pass() const noexcept { return pipeline_.shadow_pass(); }
    [[nodiscard]] const assets::GpuMeshModel* cached_model(int cache_idx) const noexcept {
        return pipeline_.cached_model(cache_idx);
    }
    [[nodiscard]] scripting::NativeScriptHost& script_host() noexcept { return runtime_.script_host(); }
    [[nodiscard]] const scripting::NativeScriptHost& script_host() const noexcept { return runtime_.script_host(); }
    [[nodiscard]] IrigeEcsWorld* ecs_world() noexcept { return runtime_.ecs_world(); }
    [[nodiscard]] const IrigeEcsWorld* ecs_world() const noexcept { return runtime_.ecs_world(); }
    [[nodiscard]] std::uint32_t last_draw_calls() const noexcept { return pipeline_.last_stats().draw_calls; }
    [[nodiscard]] std::uint32_t last_visible_entities() const noexcept {
        return pipeline_.last_stats().visible_entities;
    }
    [[nodiscard]] std::uint32_t last_total_entities() const noexcept { return runtime_.last_total_entities(); }
    [[nodiscard]] SimulationState simulation_state() const noexcept { return runtime_.simulation_state(); }
    [[nodiscard]] scene::NodeId selected_node_id() const noexcept { return ctx_.selected_node_id; }
    void select_node(scene::NodeId id) noexcept { ctx_.selected_node_id = id; }

    // Stage 7 modular accessors
    [[nodiscard]] runtime::EngineRuntime& runtime() noexcept { return runtime_; }
    [[nodiscard]] const runtime::EngineRuntime& runtime() const noexcept { return runtime_; }
    [[nodiscard]] rhi::RenderPipeline& render_pipeline() noexcept { return pipeline_; }
    [[nodiscard]] const rhi::RenderPipeline& render_pipeline() const noexcept { return pipeline_; }
    [[nodiscard]] core::FrameProfiler& profiler() noexcept { return profiler_; }
    [[nodiscard]] const core::FrameProfiler& profiler() const noexcept { return profiler_; }
    [[nodiscard]] audio::AudioEngine& audio_engine() noexcept { return runtime_.audio_engine(); }
    [[nodiscard]] const audio::AudioEngine& audio_engine() const noexcept { return runtime_.audio_engine(); }
    [[nodiscard]] BlenderBridgeService& blender_bridge() noexcept { return blender_bridge_; }
    [[nodiscard]] const BlenderBridgeService& blender_bridge() const noexcept { return blender_bridge_; }
    [[nodiscard]] ViewportPanel& viewport_panel() noexcept { return viewport_panel_; }
    void select_bottom_tab(BottomTab tab) noexcept { asset_console_panel_.select_tab(tab); }

private:
    void build_default_dock_layout(unsigned int dockspace_id, float width, float height);
    void draw_main_menu_bar();
    void draw_dockspace();
    void draw_top_toolbar(const core::LinearArena& frame_arena, const core::FrameTimer& timer);

    void open_scene_dialog();
    void open_export_dialog();
    void draw_export_modal();
    void save_scene_current_or_prompt();
    void reset_undo_baseline() noexcept;
    void commit_pending_undo() noexcept;
    void mark_scene_dirty() noexcept;
    void clear_scene_dirty() noexcept;
    void update_window_title() noexcept;
    void log_message(IrigeLogLevel level, const char* msg) noexcept;
    void select_default_node_after_load() noexcept;
    bool try_load_project_main_scene();
    void present_imgui_frame() noexcept;

    static void cb_log(void* user, IrigeLogLevel level, const char* msg) noexcept;
    static void cb_mark_dirty(void* user) noexcept;
    static bool cb_load_scene(void* user, const std::filesystem::path& path);
    static void cb_refresh_assets(void* user);
    static void cb_record_undo(void* user, const char* label) noexcept;
    static void cb_mark_continuous_edit(void* user, const char* label) noexcept;
    static void cb_terrain_stats(
        void* user,
        std::uint32_t grid_size,
        std::uint32_t seed,
        float max_height,
        rhi::QualityPreset quality) noexcept;

    GLFWwindow* window_{nullptr};
    bool imgui_initialized_{false};

    std::filesystem::path exe_dir_{};
    std::filesystem::path engine_root_{};
    std::filesystem::path project_root_{};
    std::filesystem::path current_scene_path_{};
    ProjectManifest active_project_{};
    ProjectManager project_manager_{};
    SceneFileDialog scene_dialog_{};
    bool project_manager_open_{false};
    bool export_modal_request_{false};
    char export_dir_buf_[512]{};
    ExportResult last_export_result_{};
    bool has_export_result_{false};

    UndoStack undo_stack_{};
    bool has_pending_undo_{false};
    char pending_undo_label_[64]{};

    std::string ini_path_{};
    bool ini_existed_on_startup_{false};
    bool layout_initialized_{false};
    char last_window_title_[256]{};

    runtime::EngineRuntime runtime_{};
    rhi::RenderPipeline pipeline_{};
    BlenderBridgeService blender_bridge_{};
    core::FrameProfiler profiler_{};
    ConsoleLog console_{};
    EditorContext ctx_{};

    SceneTreePanel scene_tree_panel_{};
    InspectorPanel inspector_panel_{};
    ViewportPanel viewport_panel_{};
    AssetConsolePanel asset_console_panel_{};

    bool prev_f1_{false};
    bool prev_ctrl_s_{false};
    bool prev_ctrl_o_{false};
    bool prev_ctrl_z_{false};
    bool prev_ctrl_y_{false};
};

}  // namespace irige::editor
