#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "assets/gltf_importer.hpp"
#include "core/arena.hpp"
#include "core/timer.hpp"
#include "editor/console_log.hpp"
#include "irige/c_api.h"
#include "irige/script_api.h"
#include "rhi/framebuffer.hpp"
#include "rhi/instanced_pass.hpp"
#include "rhi/mesh_library.hpp"
#include "rhi/mesh_pass.hpp"
#include "rhi/renderer.hpp"
#include "rhi/shadow_pass.hpp"
#include "scene/camera.hpp"
#include "scene/scene.hpp"
#include "scripting/native_script_host.hpp"

struct GLFWwindow;

namespace irige::editor {

enum class SimulationState : std::uint8_t {
    Stopped = 0,
    Playing,
    Paused,
};

struct CachedAssetEntry {
    char name[128]{};
    char full_path[1024]{};
    std::uint64_t size_bytes{0};
    bool is_directory{false};
    bool is_script_library{false};
    bool is_model_asset{false};
};

/// Godot-inspired Stage 2 Editor hosting the docked workspace, 3D FBO viewport,
/// scene inspector, asset browser, output console, and hot-reloadable native scripts.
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
        const std::filesystem::path& project_root,
        bool persist_layout = true);

    void shutdown() noexcept;

    void tick_and_render(core::LinearArena& frame_arena, core::FrameTimer& timer);

    void enter_play_mode();
    void toggle_pause_mode();
    void stop_play_mode();
    void reload_scripts();
    void set_wireframe(bool enabled) noexcept;
    void respawn_swarm();

    [[nodiscard]] bool is_wireframe() const noexcept { return wireframe_; }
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
    void draw_dockspace();
    void draw_top_toolbar(const core::LinearArena& frame_arena, const core::FrameTimer& timer);
    void draw_scene_tree_panel();
    void draw_scene_tree_node(const scene::SceneNode& node);
    void draw_inspector_panel();
    void draw_viewport_panel_and_render(core::LinearArena& frame_arena, core::FrameTimer& timer);
    void draw_asset_browser_panel();
    void draw_output_console_panel();

    void step_simulation(core::FrameTimer& timer, bool allow_camera_controls);
    void regenerate_terrain();
    void refresh_asset_browser();
    void attach_default_example_scripts();
    bool assign_node_model(scene::SceneNode& node, std::string_view raw_path);
    void spawn_or_assign_model_from_browser(std::string_view raw_path);
    void log_message(IrigeLogLevel level, const char* msg) noexcept;

    static void api_log(void* ctx, IrigeLogLevel level, const char* message);
    static IrigeNodeId api_find_node(void* ctx, const char* name);
    static int api_get_node_transform(void* ctx, IrigeNodeId node_id, IrigeTransform* out_transform);
    static int api_set_node_transform(void* ctx, IrigeNodeId node_id, const IrigeTransform* transform);
    static float api_get_sun_angle(void* ctx);
    static void api_set_sun_angle(void* ctx, float angle_radians);
    static std::uint32_t api_get_entity_count(void* ctx);
    static std::uint32_t api_spawn_swarm(void* ctx, std::uint32_t count);

    GLFWwindow* window_{nullptr};
    rhi::IRenderer* renderer_{nullptr};
    bool imgui_initialized_{false};

    std::filesystem::path exe_dir_{};
    std::filesystem::path project_root_{};
    std::filesystem::path browser_dir_{};
    std::string ini_path_{};
    bool ini_existed_on_startup_{false};
    bool layout_initialized_{false};

    scene::Scene scene_{};
    scene::Camera camera_{};
    scene::NodeId selected_node_id_{scene::kInvalidNodeId};
    scene::SceneSnapshot play_snapshot_{};
    bool has_play_snapshot_{false};
    std::uint32_t added_node_counter_{1};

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
    std::uint32_t last_draw_calls_{0};
    std::uint32_t last_visible_entities_{0};
    std::uint32_t last_total_entities_{0};

    scripting::NativeScriptHost script_host_{};
    ConsoleLog console_{};

    SimulationState sim_state_{SimulationState::Stopped};
    bool wireframe_{false};
    bool prev_f1_{false};
    bool terrain_dirty_{false};
    bool viewport_looking_{false};
    double elapsed_time_{0.0};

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
