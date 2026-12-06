#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

#include "animation/animation_player.hpp"
#include "assets/skeleton.hpp"
#include "audio/audio_engine.hpp"
#include "core/profiler.hpp"
#include "core/service_registry.hpp"
#include "core/timer.hpp"
#include "irige/c_api.h"
#include "irige/script_api.h"
#include "rhi/renderer.hpp"
#include "scene/camera.hpp"
#include "scene/picking.hpp"
#include "scene/scene.hpp"
#include "scripting/native_script_host.hpp"

namespace irige::runtime {

enum class SimulationState : std::uint8_t {
    Stopped = 0,
    Playing,
    Paused,
};

struct RuntimeControlInput {
    bool allow_fly_camera{false};
    float fly_forward{0.0f};
    float fly_right{0.0f};
    float fly_up{0.0f};
    bool fly_sprint{false};
    float sun_azimuth_delta_dir{0.0f};
};

struct RuntimeHooks {
    void* user_data{nullptr};
    void* render_user_data{nullptr};
    bool force_null_audio{false};
    void (*log)(void* user, IrigeLogLevel level, const char* message) noexcept{nullptr};
    void (*on_scene_dirty)(void* user) noexcept{nullptr};
    void (*upload_terrain)(void* render_user, const rhi::MeshDataView& mesh){nullptr};
    bool (*assign_node_model)(void* render_user, scene::SceneNode& node, std::string_view raw_path){nullptr};
    void (*clear_model_cache)(void* render_user) noexcept{nullptr};
    scene::LocalBounds (*lookup_node_bounds)(void* render_user, const scene::SceneNode& node) noexcept{nullptr};
    const assets::Skeleton* (*lookup_node_skeleton)(void* render_user, const scene::SceneNode& node) noexcept{nullptr};
    void (*resize_shadow_map)(void* render_user, int resolution) noexcept{nullptr};
    void (*on_terrain_stats)(
        void* user,
        std::uint32_t grid_size,
        std::uint32_t seed,
        float max_height,
        rhi::QualityPreset quality) noexcept{nullptr};
};

/// Headless simulation runtime owning `Scene`, `IrigeEcsWorld`, `IrigePhysicsWorld`,
/// `NativeScriptHost`, Play/Pause/Stop state, snapshots, and fixed-timestep stepping.
/// Completely decoupled from ImGui/GLFW/OpenGL so standalone game targets can link it directly.
class EngineRuntime {
public:
    EngineRuntime() = default;
    ~EngineRuntime();

    EngineRuntime(const EngineRuntime&) = delete;
    EngineRuntime& operator=(const EngineRuntime&) = delete;

    bool init(
        const std::filesystem::path& exe_dir,
        const std::filesystem::path& engine_root,
        const std::filesystem::path& project_root,
        rhi::QualityPreset initial_quality,
        const RuntimeHooks& hooks = {});

    void shutdown() noexcept;

    void set_project_paths(
        const std::filesystem::path& project_root,
        const std::filesystem::path& exe_dir,
        const std::filesystem::path& engine_root);

    void set_hooks(const RuntimeHooks& hooks) noexcept { hooks_ = hooks; }

    void setup_starter_scene();
    bool new_scene();
    bool save_scene(const std::filesystem::path& resolved_path);
    bool load_scene(const std::filesystem::path& resolved_path);

    void enter_play_mode();
    void toggle_pause_mode();
    void stop_play_mode();
    void reload_scripts();
    void respawn_swarm();
    void regenerate_terrain(bool ground_starter_nodes = false);
    void sync_terrain_heightmaps() noexcept;
    void sync_physics_colliders() noexcept;
    static constexpr std::size_t kMaxAnimatedNodes = 64;

    bool sync_audio_source(const scene::SceneNode& node);
    void sync_all_audio_sources();
    void sync_all_animations(bool reset_pose = false) noexcept;
    void sync_node_animation(scene::SceneNode& node) noexcept;
    bool play_node_animation(scene::NodeId node_id, int clip_index, float crossfade_sec) noexcept;
    bool set_node_animation_time(scene::NodeId node_id, float time_sec) noexcept;
    void sync_after_snapshot_restore(const scene::SceneSnapshot& prev);
    void rebuild_scene_gpu_and_ecs();
    void attach_default_example_scripts();

    /// Advances simulation for all fixed timesteps accumulated in `timer`.
    void step(
        core::FrameTimer& timer,
        const RuntimeControlInput& ctrl,
        core::FrameProfiler* profiler = nullptr);

    void update_follow_camera_transform(
        const scene::SceneNode& player,
        float dt,
        bool snap_immediate) noexcept;
    void orbit_follow_camera(float delta_yaw_deg, float delta_pitch_deg) noexcept;
    void set_play_character_input(float forward, float right, bool sprint, bool jump_pressed) noexcept;
    void set_character_test_input(float forward, float right, bool sprint, bool jump) noexcept;

    void mark_colliders_dirty() noexcept { colliders_dirty_ = true; }
    void mark_terrain_dirty() noexcept { terrain_dirty_ = true; }
    [[nodiscard]] bool terrain_dirty() const noexcept { return terrain_dirty_; }
    void flush_dirty_terrain() {
        if (terrain_dirty_) {
            regenerate_terrain(true);
        }
    }

    void advance_elapsed(double dt) noexcept { elapsed_time_ += dt; }
    [[nodiscard]] double elapsed_time() const noexcept { return elapsed_time_; }

    [[nodiscard]] scene::SceneNode* find_follow_character() noexcept;
    [[nodiscard]] const scene::SceneNode* find_follow_character() const noexcept;
    [[nodiscard]] float sample_terrain_height(float x, float z) const noexcept;
    [[nodiscard]] scene::LocalBounds lookup_node_bounds(const scene::SceneNode& node) const noexcept;
    [[nodiscard]] const assets::Skeleton* lookup_node_skeleton(const scene::SceneNode& node) const noexcept;
    [[nodiscard]] const animation::AnimationPlayer* find_animation_player(scene::NodeId node_id) const noexcept;
    [[nodiscard]] std::span<const glm::mat4> node_skin_matrices(scene::NodeId node_id) const noexcept;
    [[nodiscard]] scene::NodeId pick_viewport_point(
        glm::vec2 point_px,
        glm::vec2 rect_min_px,
        glm::vec2 rect_size_px) const noexcept;

    [[nodiscard]] std::string resolve_asset_file(std::string_view raw_path) const;

    [[nodiscard]] static std::string resolve_asset_file(
        const std::filesystem::path& exe_dir,
        const std::filesystem::path& project_root,
        const std::filesystem::path& engine_root,
        std::string_view raw_path);

    [[nodiscard]] scene::Scene& scene() noexcept { return scene_; }
    [[nodiscard]] const scene::Scene& scene() const noexcept { return scene_; }
    [[nodiscard]] scene::Camera& camera() noexcept { return camera_; }
    [[nodiscard]] const scene::Camera& camera() const noexcept { return camera_; }
    [[nodiscard]] scripting::NativeScriptHost& script_host() noexcept { return script_host_; }
    [[nodiscard]] const scripting::NativeScriptHost& script_host() const noexcept { return script_host_; }
    [[nodiscard]] IrigeEcsWorld* ecs_world() noexcept { return ecs_world_; }
    [[nodiscard]] const IrigeEcsWorld* ecs_world() const noexcept { return ecs_world_; }
    [[nodiscard]] IrigePhysicsWorld* physics_world() noexcept { return physics_world_; }
    [[nodiscard]] const IrigePhysicsWorld* physics_world() const noexcept { return physics_world_; }
    [[nodiscard]] audio::AudioEngine& audio_engine() noexcept { return audio_engine_; }
    [[nodiscard]] const audio::AudioEngine& audio_engine() const noexcept { return audio_engine_; }
    [[nodiscard]] core::EngineServiceRegistry& service_registry() noexcept { return service_registry_; }
    [[nodiscard]] const core::EngineServiceRegistry& service_registry() const noexcept { return service_registry_; }

    [[nodiscard]] SimulationState simulation_state() const noexcept { return sim_state_; }
    [[nodiscard]] bool is_follow_camera_active() const noexcept { return follow_camera_active_; }
    [[nodiscard]] std::uint32_t last_total_entities() const noexcept { return last_total_entities_; }
    void set_last_total_entities(std::uint32_t count) noexcept { last_total_entities_ = count; }

    [[nodiscard]] const std::filesystem::path& exe_dir() const noexcept { return exe_dir_; }
    [[nodiscard]] const std::filesystem::path& engine_root() const noexcept { return engine_root_; }
    [[nodiscard]] const std::filesystem::path& project_root() const noexcept { return project_root_; }

    void log_message(IrigeLogLevel level, const char* msg) const noexcept;
    static scene::LocalBounds lookup_bounds_cb(const scene::SceneNode& node, void* user_data) noexcept;

private:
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
    struct AnimSlot {
        scene::NodeId node_id{scene::kInvalidNodeId};
        animation::AnimationPlayer player{};
        int last_auto_clip{-1};
        int last_model_cache_idx{-1};
        bool bound{false};
    };

    [[nodiscard]] AnimSlot* find_anim_slot(scene::NodeId node_id) noexcept;
    [[nodiscard]] const AnimSlot* find_anim_slot(scene::NodeId node_id) const noexcept;
    [[nodiscard]] AnimSlot* acquire_anim_slot(scene::NodeId node_id) noexcept;
    void clear_anim_slots() noexcept;
    void step_animations(float dt, core::FrameProfiler* profiler) noexcept;
    void step_characters_fixed(float fdt, core::FrameProfiler* profiler) noexcept;
    void shutdown_scene_service() noexcept;
    void shutdown_physics_service() noexcept;
    void register_core_services() noexcept;

    static int api_play_audio_node(void* ctx, std::int32_t node_id);
    static int api_stop_audio_node(void* ctx, std::int32_t node_id);
    static int api_set_audio_volume(void* ctx, std::int32_t node_id, float volume);
    static int api_play_animation(
        void* ctx,
        std::int32_t node_id,
        std::int32_t clip_index,
        float crossfade_sec);

    std::filesystem::path exe_dir_{};
    std::filesystem::path engine_root_{};
    std::filesystem::path project_root_{};
    RuntimeHooks hooks_{};

    scene::Scene scene_{};
    scene::Camera camera_{};
    scene::SceneSnapshot play_snapshot_{};
    bool has_play_snapshot_{false};

    IrigeEcsWorld* ecs_world_{nullptr};
    IrigeEcsWorld* ecs_play_snapshot_{nullptr};
    IrigePhysicsWorld* physics_world_{nullptr};
    scripting::NativeScriptHost script_host_{};
    audio::AudioEngine audio_engine_{};
    std::array<AnimSlot, kMaxAnimatedNodes> anim_slots_{};
    core::EngineServiceRegistry service_registry_{};
    core::ServiceAdapter<EngineRuntime, &EngineRuntime::shutdown_scene_service> scene_service_{};
    core::ServiceAdapter<EngineRuntime, &EngineRuntime::shutdown_physics_service> physics_service_{};
    core::ServiceAdapter<audio::AudioEngine, &audio::AudioEngine::shutdown> audio_service_{};
    core::ServiceAdapter<EngineRuntime, &EngineRuntime::clear_anim_slots> animation_service_{};
    core::ServiceAdapter<scripting::NativeScriptHost, &scripting::NativeScriptHost::shutdown> script_service_{};

    SimulationState sim_state_{SimulationState::Stopped};
    bool colliders_dirty_{true};
    bool terrain_dirty_{false};
    double elapsed_time_{0.0};
    std::uint32_t last_total_entities_{0};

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
};

}  // namespace irige::runtime
