#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "assets/gltf_importer.hpp"
#include "core/arena.hpp"
#include "core/timer.hpp"
#include "editor/console_log.hpp"
#include "editor/project_manager.hpp"
#include "irige/c_api.h"
#include "irige/script_api.h"
#include "rhi/framebuffer.hpp"
#include "rhi/instanced_pass.hpp"
#include "rhi/mesh_library.hpp"
#include "rhi/mesh_pass.hpp"
#include "rhi/renderer.hpp"
#include "rhi/shadow_pass.hpp"
#include "scene/camera.hpp"
#include "scene/picking.hpp"
#include "scene/scene.hpp"
#include "scripting/native_script_host.hpp"

struct GLFWwindow;

namespace irige::editor {

enum class SimulationState : std::uint8_t {
    Stopped = 0,
    Playing,
    Paused,
};

enum class GizmoOperation : std::uint8_t {
    Translate = 0,
    Rotate,
    Scale,
};

struct CachedAssetEntry {
    char name[128]{};
    char full_path[1024]{};
    std::uint64_t size_bytes{0};
    bool is_directory{false};
    bool is_script_library{false};
    bool is_model_asset{false};
    bool is_scene_file{false};
};

/// Godot-inspired Editor hosting the docked workspace, 3D FBO viewport,
/// ImGuizmo transform manipulation, click-to-pick raycasting, `.irige` serialization,
/// Project Manager switching, and hot-reloadable native scripts.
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
        const std::filesystem::path& history_file = ProjectManager::default_recent_file_path());

    void shutdown() noexcept;

    void tick_and_render(core::LinearArena& frame_arena, core::FrameTimer& timer);

    void enter_play_mode();
    void toggle_pause_mode();
    void stop_play_mode();
    void reload_scripts();
    void set_wireframe(bool enabled) noexcept;
    void respawn_swarm();

    // Stage 5: Scene management, project switching, gizmos, and viewport picking
    bool new_scene();
    bool save_scene(const std::filesystem::path& path);
    bool load_scene(const std::filesystem::path& path);
    bool switch_project(const ProjectManifest& project);
    void frame_selected_node() noexcept;

    void set_gizmo_operation(GizmoOperation op) noexcept { gizmo_op_ = op; }
    [[nodiscard]] GizmoOperation gizmo_operation() const noexcept { return gizmo_op_; }
    void set_gizmo_world_space(bool world) noexcept { gizmo_world_space_ = world; }
    [[nodiscard]] bool gizmo_world_space() const noexcept { return gizmo_world_space_; }
    void set_gizmo_snap(bool snap) noexcept { gizmo_snap_ = snap; }
    [[nodiscard]] bool gizmo_snap() const noexcept { return gizmo_snap_; }

    // Stage 6: Rust Spatial-Hash Physics, CharacterBody3D & Spring-Arm Follow Camera
    void sync_physics_colliders() noexcept;
    void set_character_test_input(float forward, float right, bool sprint, bool jump) noexcept;
    [[nodiscard]] bool is_follow_camera_active() const noexcept { return follow_camera_active_; }
    [[nodiscard]] IrigePhysicsWorld* physics_world() noexcept { return physics_world_; }
    [[nodiscard]] const IrigePhysicsWorld* physics_world() const noexcept { return physics_world_; }

    [[nodiscard]] scene::LocalBounds lookup_node_bounds(const scene::SceneNode& node) const noexcept;
    [[nodiscard]] scene::NodeId pick_viewport_point(
        glm::vec2 point_px,
        glm::vec2 rect_min_px,
        glm::vec2 rect_size_px) const noexcept;

    [[nodiscard]] bool is_wireframe() const noexcept { return wireframe_; }
    [[nodiscard]] bool scene_dirty() const noexcept { return scene_dirty_; }
    [[nodiscard]] const std::filesystem::path& current_scene_path() const noexcept { return current_scene_path_; }
    [[nodiscard]] const ProjectManifest& active_project() const noexcept { return active_project_; }
    [[nodiscard]] scene::Scene& scene() noexcept { return scene_; }
    [[nodiscard]] const scene::Scene& scene() const noexcept { return scene_; }
    [[nodiscard]] scene::Camera& camera() noexcept { return camera_; }
    [[nodiscard]] const scene::Camera& camera() const noexcept { return camera_; }
    [[nodiscard]] ConsoleLog& console() noexcept { return console_; }
    [[nodiscard]] const rhi::Framebuffer& viewport_framebuffer() const noexcept { return viewport_fbo_; }
    [[nodiscard]] const rhi::ShadowPass& shadow_pass() const noexcept { return shadow_pass_; }
    [[nodiscard]] const assets::GpuMeshModel* cached_model(int cache_idx) const noexcept;
    [[nodiscard]] scripting::NativeScriptHost& script_host() noexcept { return script_host_; }
    [[nodiscard]] const scripting::NativeScriptHost& script_host() const noexcept { return script_host_; }
    [[nodiscard]] IrigeEcsWorld* ecs_world() noexcept { return ecs_world_; }
    [[nodiscard]] const IrigeEcsWorld* ecs_world() const noexcept { return ecs_world_; }
    [[nodiscard]] std::uint32_t last_draw_calls() const noexcept { return last_draw_calls_; }
    [[nodiscard]] std::uint32_t last_visible_entities() const noexcept { return last_visible_entities_; }
    [[nodiscard]] std::uint32_t last_total_entities() const noexcept { return last_total_entities_; }
    [[nodiscard]] SimulationState simulation_state() const noexcept { return sim_state_; }
    [[nodiscard]] scene::NodeId selected_node_id() const noexcept { return selected_node_id_; }
    void select_node(scene::NodeId id) noexcept { selected_node_id_ = id; }

private:
    void build_default_dock_layout(unsigned int dockspace_id, float width, float height);
    void draw_main_menu_bar();
    void draw_dockspace();
    void draw_top_toolbar(const core::LinearArena& frame_arena, const core::FrameTimer& timer);
    void draw_scene_tree_panel();
    void draw_scene_tree_node(const scene::SceneNode& node);
    void draw_inspector_panel();
    void draw_viewport_panel_and_render(core::LinearArena& frame_arena, core::FrameTimer& timer, double frame_dt);
    void draw_asset_browser_panel();
    void draw_output_console_panel();
    void draw_scene_file_modals();

    void step_simulation(core::FrameTimer& timer, bool allow_camera_controls);
    void update_follow_camera_transform(
        const scene::SceneNode& player,
        float dt,
        bool snap_immediate) noexcept;
    [[nodiscard]] scene::SceneNode* find_follow_character() noexcept;
    void regenerate_terrain(bool ground_starter_nodes = false);
    void rebuild_scene_gpu_and_ecs();
    void refresh_asset_browser();
    void refresh_scene_modal_files();
    void open_scene_dialog();
    void save_scene_current_or_prompt();
    void attach_default_example_scripts();
    bool assign_node_model(scene::SceneNode& node, std::string_view raw_path);
    void spawn_or_assign_model_from_browser(std::string_view raw_path);
    void mark_scene_dirty() noexcept;
    void clear_scene_dirty() noexcept;
    void update_window_title() noexcept;
    void log_message(IrigeLogLevel level, const char* msg) noexcept;

    static scene::LocalBounds lookup_bounds_cb(const scene::SceneNode& node, void* user_data) noexcept;

    static void api_log(void* ctx, IrigeLogLevel level, const char* message);
    static IrigeNodeId api_find_node(void* ctx, const char* name);
    static int api_get_node_transform(void* ctx, IrigeNodeId node_id, IrigeTransform* out_transform);
    static int api_set_node_transform(void* ctx, IrigeNodeId node_id, const IrigeTransform* transform);
    static float api_get_sun_angle(void* ctx);
    static void api_set_sun_angle(void* ctx, float angle_radians);
    static std::uint32_t api_get_entity_count(void* ctx);
    static std::uint32_t api_spawn_swarm(void* ctx, std::uint32_t count);
    static int api_get_character_grounded(void* ctx, IrigeNodeId node_id);
    static int api_apply_character_impulse(void* ctx, IrigeNodeId node_id, const IrigeVec3* impulse);

    GLFWwindow* window_{nullptr};
    rhi::IRenderer* renderer_{nullptr};
    bool imgui_initialized_{false};

    std::filesystem::path exe_dir_{};
    std::filesystem::path engine_root_{};
    std::filesystem::path project_root_{};
    std::filesystem::path browser_dir_{};
    std::filesystem::path current_scene_path_{};
    ProjectManifest active_project_{};
    ProjectManager project_manager_{};
    bool project_manager_open_{false};
    std::string ini_path_{};
    bool ini_existed_on_startup_{false};
    bool layout_initialized_{false};

    scene::Scene scene_{};
    scene::Camera camera_{};
    scene::NodeId selected_node_id_{scene::kInvalidNodeId};
    scene::SceneSnapshot play_snapshot_{};
    bool has_play_snapshot_{false};
    bool scene_dirty_{false};
    std::uint32_t added_node_counter_{1};
    char last_window_title_[256]{};

    static constexpr std::size_t kMaxModelAssets = 32;
    struct CachedModelAsset {
        char path[scene::kMaxScriptPathLen]{};
        assets::GpuMeshModel model{};
        bool loaded{false};
    };

    rhi::Framebuffer viewport_fbo_{};
    rhi::MeshLibrary mesh_library_{};
    rhi::InstancedPass instanced_pass_{};
    rhi::ShadowPass shadow_pass_{};
    rhi::MeshPass mesh_pass_{};
    std::array<CachedModelAsset, kMaxModelAssets> model_cache_{};

    IrigeEcsWorld* ecs_world_{nullptr};
    IrigeEcsWorld* ecs_play_snapshot_{nullptr};
    IrigePhysicsWorld* physics_world_{nullptr};
    bool colliders_dirty_{true};

    // Spring-arm follow camera & CharacterBody3D runtime input (Play mode)
    bool follow_camera_active_{false};
    float follow_yaw_deg_{-90.0f};
    float follow_pitch_deg_{-18.0f};
    glm::vec3 follow_pivot_pos_{0.0f};
    float follow_current_arm_{6.0f};
    float play_input_fwd_{0.0f};
    float play_input_right_{0.0f};
    bool play_input_sprint_{false};
    bool play_input_jump_{false};
    bool has_test_char_input_{false};
    float test_char_fwd_{0.0f};
    float test_char_right_{0.0f};
    bool test_char_sprint_{false};
    bool test_char_jump_{false};

    std::uint32_t last_draw_calls_{0};
    std::uint32_t last_visible_entities_{0};
    std::uint32_t last_total_entities_{0};

    scripting::NativeScriptHost script_host_{};
    ConsoleLog console_{};

    SimulationState sim_state_{SimulationState::Stopped};
    bool wireframe_{false};
    bool prev_f1_{false};
    bool prev_ctrl_s_{false};
    bool prev_ctrl_o_{false};
    bool terrain_dirty_{false};
    bool viewport_looking_{false};
    bool lmb_press_in_viewport_{false};
    float lmb_press_x_{0.0f};
    float lmb_press_y_{0.0f};
    double elapsed_time_{0.0};

    // Gizmo state
    GizmoOperation gizmo_op_{GizmoOperation::Translate};
    bool gizmo_world_space_{false};
    bool gizmo_snap_{false};

    // Smooth camera focus interpolation (F hotkey)
    bool focus_anim_active_{false};
    float focus_elapsed_{0.0f};
    glm::vec3 focus_start_pos_{0.0f};
    glm::vec3 focus_target_pos_{0.0f};
    float focus_start_yaw_{0.0f};
    float focus_target_yaw_{0.0f};
    float focus_start_pitch_{0.0f};
    float focus_target_pitch_{0.0f};

    // Scene open / save modal state (zero heap alloc during steady frames)
    bool request_open_scene_modal_{false};
    bool request_save_scene_modal_{false};
    char scene_modal_path_[512]{"scenes/untitled.irige"};
    char scene_modal_error_[256]{};
    std::vector<std::string> modal_scene_files_{};

    // Cached Asset Browser directory entries (updated only on navigation/refresh, never per-frame)
    char browser_dir_display_[1024]{};
    std::vector<CachedAssetEntry> browser_entries_{};
    int selected_browser_index_{-1};

    // Output Console filters
    bool show_info_{true};
    bool show_warn_{true};
    bool show_error_{true};
    bool console_auto_scroll_{true};
    std::uint64_t last_console_seq_{0};
};

}  // namespace irige::editor
