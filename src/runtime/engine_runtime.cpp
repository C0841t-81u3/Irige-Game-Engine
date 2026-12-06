#include "runtime/engine_runtime.hpp"

#include <cstdio>

#include "scene/scene_serializer.hpp"

namespace irige::runtime {

EngineRuntime::~EngineRuntime() {
    shutdown();
}

std::string EngineRuntime::resolve_asset_file(
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& project_root,
    const std::filesystem::path& engine_root,
    std::string_view raw_path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path direct(raw_path);
    if (direct.is_absolute() && fs::exists(direct, ec)) {
        return direct.string();
    }
    const fs::path p_proj = project_root / direct;
    if (!project_root.empty() && fs::exists(p_proj, ec)) {
        return p_proj.string();
    }
    if (fs::exists(direct, ec)) {
        return direct.string();
    }
    const fs::path p_exe = exe_dir / direct;
    if (!exe_dir.empty() && fs::exists(p_exe, ec)) {
        return p_exe.string();
    }
    const fs::path p_eng = engine_root / direct;
    if (!engine_root.empty() && fs::exists(p_eng, ec)) {
        return p_eng.string();
    }
    return direct.string();
}

std::string EngineRuntime::resolve_asset_file(std::string_view raw_path) const {
    return resolve_asset_file(exe_dir_, project_root_, engine_root_, raw_path);
}

void EngineRuntime::shutdown_scene_service() noexcept {
    has_play_snapshot_ = false;
    last_total_entities_ = 0;
}

void EngineRuntime::shutdown_physics_service() noexcept {
    if (physics_world_) {
        irige_physics_destroy(physics_world_);
        physics_world_ = nullptr;
    }
    if (ecs_play_snapshot_) {
        irige_ecs_destroy(ecs_play_snapshot_);
        ecs_play_snapshot_ = nullptr;
    }
    if (ecs_world_) {
        irige_ecs_destroy(ecs_world_);
        ecs_world_ = nullptr;
    }
}

void EngineRuntime::register_core_services() noexcept {
    service_registry_.clear();
    scene_service_.bind("SceneService", this);
    physics_service_.bind("PhysicsService", this);
    animation_service_.bind("AnimationService", this);
    audio_service_.bind("AudioService", &audio_engine_);
    script_service_.bind("ScriptService", &script_host_);

    service_registry_.register_service(core::EngineServiceId::Scene, &scene_service_);
    service_registry_.register_service(core::EngineServiceId::Physics, &physics_service_);
    service_registry_.register_service(core::EngineServiceId::Animation, &animation_service_);
    service_registry_.register_service(core::EngineServiceId::Audio, &audio_service_);
    service_registry_.register_service(core::EngineServiceId::Script, &script_service_);
}

bool EngineRuntime::init(
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& engine_root,
    const std::filesystem::path& project_root,
    rhi::QualityPreset initial_quality,
    const RuntimeHooks& hooks) {
    shutdown();

    exe_dir_ = exe_dir;
    engine_root_ = engine_root;
    project_root_ = project_root;
    hooks_ = hooks;

    scene_.reset_default(initial_quality);
    scene_.sync_to_camera(camera_);

    ecs_world_ = irige_ecs_create(IRIGE_ECS_MAX_ENTITIES);
    ecs_play_snapshot_ = irige_ecs_create(IRIGE_ECS_MAX_ENTITIES);
    physics_world_ = irige_physics_create(IRIGE_PHYSICS_MAX_COLLIDERS);
    if (!ecs_world_ || !ecs_play_snapshot_ || !physics_world_) {
        log_message(IRIGE_LOG_ERROR, "[ECS/Physics] Failed to allocate Rust ECS or Physics worlds");
        shutdown();
        return false;
    }

    const IrigeEngineAPI engine_api{
        this,
        &EngineRuntime::api_log,
        &EngineRuntime::api_find_node,
        &EngineRuntime::api_get_node_transform,
        &EngineRuntime::api_set_node_transform,
        &EngineRuntime::api_get_sun_angle,
        &EngineRuntime::api_set_sun_angle,
        &EngineRuntime::api_get_entity_count,
        &EngineRuntime::api_spawn_swarm,
        &EngineRuntime::api_get_character_grounded,
        &EngineRuntime::api_apply_character_impulse,
        &EngineRuntime::api_play_audio_node,
        &EngineRuntime::api_stop_audio_node,
        &EngineRuntime::api_set_audio_volume,
        &EngineRuntime::api_play_animation,
    };
    script_host_.init(engine_api, exe_dir_);

    audio::AudioEngineInitDesc audio_desc{};
    audio_desc.force_null_backend = hooks_.force_null_audio;
    audio_desc.log_user_data = hooks_.user_data;
    audio_desc.log_fn = hooks_.log;
    audio_engine_.init(audio_desc);

    register_core_services();
    sync_terrain_heightmaps();
    return true;
}

void EngineRuntime::shutdown() noexcept {
    if (sim_state_ != SimulationState::Stopped) {
        stop_play_mode();
    }
    service_registry_.shutdown_all();
    script_host_.shutdown();
    audio_engine_.shutdown();
    clear_anim_slots();
    shutdown_physics_service();
    shutdown_scene_service();
}

void EngineRuntime::set_project_paths(
    const std::filesystem::path& project_root,
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& engine_root) {
    project_root_ = project_root;
    exe_dir_ = exe_dir;
    engine_root_ = engine_root;
}

void EngineRuntime::log_message(IrigeLogLevel level, const char* msg) const noexcept {
    if (msg && hooks_.log) {
        hooks_.log(hooks_.user_data, level, msg);
    }
}

void EngineRuntime::setup_starter_scene() {
    regenerate_terrain(true);
    if (scene::SceneNode* pillar = scene_.find_node(scene_.sample_pillar_node_id())) {
        pillar->transform.position.y = sample_terrain_height(
            pillar->transform.position.x, pillar->transform.position.z);
        if (hooks_.assign_node_model) {
            hooks_.assign_node_model(hooks_.render_user_data, *pillar, pillar->asset_path);
        }
    }
    if (scene::SceneNode* player = scene_.find_node(scene_.player_node_id())) {
        player->transform.position.y = sample_terrain_height(
            player->transform.position.x, player->transform.position.z);
        if (hooks_.assign_node_model && player->asset_path[0] != '\0') {
            hooks_.assign_node_model(hooks_.render_user_data, *player, player->asset_path);
        }
        player->character_state.position[0] = player->transform.position.x;
        player->character_state.position[1] = player->transform.position.y;
        player->character_state.position[2] = player->transform.position.z;
        player->character_state.is_grounded = 1u;
    }
    sync_physics_colliders();
    sync_all_audio_sources();
    sync_all_animations(true);
    respawn_swarm();
    attach_default_example_scripts();
}

void EngineRuntime::attach_default_example_scripts() {
    if (script_host_.can_resolve("scripts/rust_day_cycle")) {
        if (scene::SceneNode* sun = scene_.find_node(scene_.sun_node_id())) {
            scene::Scene::set_node_script(*sun, "scripts/rust_day_cycle");
            script_host_.sync_node(sun->id, sun->script_path, sun->script_enabled, false, sun->active);
        }
    }
    if (script_host_.can_resolve("scripts/cpp_camera_bob")) {
        if (scene::SceneNode* cam = scene_.find_node(scene_.camera_node_id())) {
            scene::Scene::set_node_script(*cam, "scripts/cpp_camera_bob");
            script_host_.sync_node(cam->id, cam->script_path, cam->script_enabled, false, cam->active);
        }
    }
}

bool EngineRuntime::new_scene() {
    if (sim_state_ != SimulationState::Stopped) {
        stop_play_mode();
    }
    has_play_snapshot_ = false;
    scene_.reset_default(scene_.terrain().quality);
    scene_.sync_to_camera(camera_);
    if (scene::SceneNode* pillar = scene_.find_node(scene_.sample_pillar_node_id())) {
        pillar->transform.position.y = sample_terrain_height(
            pillar->transform.position.x, pillar->transform.position.z);
    }
    if (scene::SceneNode* player = scene_.find_node(scene_.player_node_id())) {
        player->transform.position.y = sample_terrain_height(
            player->transform.position.x, player->transform.position.z);
    }
    if (scene::SceneNode* beacon = scene_.find_node(scene_.beacon_audio_node_id())) {
        beacon->transform.position.y =
            sample_terrain_height(beacon->transform.position.x, beacon->transform.position.z) + 2.5f;
    }
    rebuild_scene_gpu_and_ecs();
    attach_default_example_scripts();
    log_message(IRIGE_LOG_INFO, "[Scene] Created new default scene");
    return true;
}

bool EngineRuntime::save_scene(const std::filesystem::path& resolved_path) {
    if (resolved_path.empty()) {
        log_message(IRIGE_LOG_ERROR, "[Scene] Cannot save to empty scene path");
        return false;
    }
    scene_.sync_from_camera(camera_);

    std::string err;
    if (!scene::SceneSerializer::save(resolved_path, scene_, camera_, err)) {
        char buf[384];
        std::snprintf(buf, sizeof(buf), "[Scene] Save failed: %s", err.c_str());
        log_message(IRIGE_LOG_ERROR, buf);
        return false;
    }

    char buf[384];
    std::snprintf(buf, sizeof(buf), "[Scene] Saved '%s'", resolved_path.string().c_str());
    log_message(IRIGE_LOG_INFO, buf);
    return true;
}

bool EngineRuntime::load_scene(const std::filesystem::path& resolved_path) {
    if (resolved_path.empty()) {
        log_message(IRIGE_LOG_ERROR, "[Scene] Empty scene load path");
        return false;
    }
    if (sim_state_ != SimulationState::Stopped) {
        stop_play_mode();
    }
    has_play_snapshot_ = false;

    scene::Scene loaded_scene;
    scene::Camera loaded_cam = camera_;
    std::string err;
    if (!scene::SceneSerializer::load(resolved_path, loaded_scene, loaded_cam, err)) {
        char buf[384];
        std::snprintf(buf, sizeof(buf), "[Scene] Load failed: %s", err.c_str());
        log_message(IRIGE_LOG_ERROR, buf);
        return false;
    }

    scene_ = loaded_scene;
    camera_ = loaded_cam;
    rebuild_scene_gpu_and_ecs();

    char buf[384];
    std::snprintf(buf, sizeof(buf), "[Scene] Loaded '%s' (%zu nodes, %u entities)",
                  resolved_path.filename().string().c_str(),
                  scene_.node_count(),
                  last_total_entities_);
    log_message(IRIGE_LOG_INFO, buf);
    return true;
}

scene::LocalBounds EngineRuntime::lookup_bounds_cb(const scene::SceneNode& node, void* user_data) noexcept {
    const auto* self = static_cast<const EngineRuntime*>(user_data);
    return self ? self->lookup_node_bounds(node) : scene::LocalBounds{};
}

scene::LocalBounds EngineRuntime::lookup_node_bounds(const scene::SceneNode& node) const noexcept {
    if (node.type == scene::NodeType::MeshInstance && hooks_.lookup_node_bounds) {
        return hooks_.lookup_node_bounds(hooks_.render_user_data, node);
    }
    return scene::LocalBounds{};
}

const assets::Skeleton* EngineRuntime::lookup_node_skeleton(const scene::SceneNode& node) const noexcept {
    if ((node.type == scene::NodeType::MeshInstance || node.type == scene::NodeType::CharacterBody3D) &&
        hooks_.lookup_node_skeleton) {
        return hooks_.lookup_node_skeleton(hooks_.render_user_data, node);
    }
    return nullptr;
}

scene::NodeId EngineRuntime::pick_viewport_point(
    glm::vec2 point_px,
    glm::vec2 rect_min_px,
    glm::vec2 rect_size_px) const noexcept {
    const float aspect = rect_size_px.x / std::max(1.0f, rect_size_px.y);
    const glm::mat4 view = camera_.view_matrix();
    const glm::mat4 proj = camera_.projection_matrix(aspect);
    const scene::Ray ray = scene::screen_point_to_ray(point_px, rect_min_px, rect_size_px, view, proj);
    const scene::PickResult res = scene::pick_scene_node(
        scene_,
        ray,
        &EngineRuntime::lookup_bounds_cb,
        const_cast<EngineRuntime*>(this),
        scene_.camera_node_id());
    return res.hit ? res.node_id : scene::kInvalidNodeId;
}

}  // namespace irige::runtime
