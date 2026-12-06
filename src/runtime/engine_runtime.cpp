#include "runtime/engine_runtime.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "scene/scene_serializer.hpp"
#include "world/terrain.hpp"

namespace irige::runtime {

namespace {

constexpr float kTwoPi = 6.28318530717958647692f;

}  // namespace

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

    sync_terrain_heightmaps();
    return true;
}

void EngineRuntime::shutdown() noexcept {
    if (sim_state_ != SimulationState::Stopped) {
        stop_play_mode();
    }
    script_host_.shutdown();
    audio_engine_.shutdown();
    clear_anim_slots();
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
    has_play_snapshot_ = false;
    last_total_entities_ = 0;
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

float EngineRuntime::sample_terrain_height(float x, float z) const noexcept {
    const auto& ts = scene_.terrain();
    world::HighlandConfig cfg = world::make_highland_config(ts.quality, ts.seed);
    cfg.world_size = ts.world_size;
    cfg.max_height = ts.max_height;
    cfg.octaves = ts.octaves;
    return world::sample_highland_height(x, z, cfg);
}

void EngineRuntime::sync_terrain_heightmaps() noexcept {
    const auto& ts = scene_.terrain();
    if (ecs_world_) {
        irige_ecs_sync_heightmap(ecs_world_, ts.world_size, ts.max_height, ts.seed, ts.octaves);
    }
    if (physics_world_) {
        irige_physics_sync_heightmap(physics_world_, ts.world_size, ts.max_height, ts.seed, ts.octaves);
    }
}

void EngineRuntime::respawn_swarm() {
    if (!ecs_world_) {
        return;
    }
    const auto& ts = scene_.terrain();
    auto& sw = scene_.swarm();
    sw.entity_count = std::min(sw.entity_count, static_cast<std::uint32_t>(IRIGE_ECS_MAX_ENTITIES));

    const std::uint32_t spawned = irige_ecs_spawn_grid(
        ecs_world_,
        sw.entity_count,
        ts.world_size,
        ts.max_height,
        ts.seed,
        ts.octaves,
        sw.spawn_seed);
    last_total_entities_ = spawned;

    char msg[160];
    std::snprintf(msg, sizeof(msg), "[ECS] Spawned %u SoA entities across terrain (seed=%u)",
                  spawned, sw.spawn_seed);
    log_message(IRIGE_LOG_INFO, msg);
}

void EngineRuntime::regenerate_terrain(bool ground_starter_nodes) {
    const auto& ts = scene_.terrain();
    world::HighlandConfig cfg = world::make_highland_config(ts.quality, ts.seed);
    cfg.world_size = ts.world_size;
    cfg.max_height = ts.max_height;
    cfg.octaves = ts.octaves;

    const world::TerrainMesh mesh = world::generate_highland_terrain(cfg);
    if (hooks_.upload_terrain) {
        hooks_.upload_terrain(hooks_.render_user_data, mesh.as_view());
    }
    terrain_dirty_ = false;

    sync_terrain_heightmaps();

    if (ecs_world_) {
        irige_ecs_step(ecs_world_, 0.0f, ts.world_size * 0.45f, 0.0f, ts.world_size, ts.max_height, ts.seed);
    }
    if (ground_starter_nodes) {
        if (scene::SceneNode* pillar = scene_.find_node(scene_.sample_pillar_node_id())) {
            pillar->transform.position.y = sample_terrain_height(
                pillar->transform.position.x, pillar->transform.position.z);
        }
        if (scene::SceneNode* player = scene_.find_node(scene_.player_node_id())) {
            player->transform.position.y = sample_terrain_height(
                player->transform.position.x, player->transform.position.z);
            player->character_state.position[0] = player->transform.position.x;
            player->character_state.position[1] = player->transform.position.y;
            player->character_state.position[2] = player->transform.position.z;
            player->character_state.is_grounded = 1u;
        }
        if (scene::SceneNode* beacon = scene_.find_node(scene_.beacon_audio_node_id())) {
            beacon->transform.position.y =
                sample_terrain_height(beacon->transform.position.x, beacon->transform.position.z) + 2.5f;
        }
    }

    if (hooks_.on_terrain_stats) {
        hooks_.on_terrain_stats(hooks_.user_data, cfg.grid_size, cfg.seed, cfg.max_height, ts.quality);
    }
}

void EngineRuntime::sync_physics_colliders() noexcept {
    if (!physics_world_) {
        colliders_dirty_ = false;
        return;
    }
    irige_physics_clear_colliders(physics_world_);

    for (const scene::SceneNode& node : scene_.nodes()) {
        if (!node.active || node.type != scene::NodeType::MeshInstance) {
            continue;
        }
        const scene::LocalBounds bounds = lookup_node_bounds(node);
        if (!bounds.valid) {
            continue;
        }

        const glm::mat4 world_m = scene_.world_matrix(node.id);
        const glm::vec3 local_center = (bounds.min + bounds.max) * 0.5f;
        const glm::vec3 local_half = glm::max((bounds.max - bounds.min) * 0.5f, glm::vec3{0.02f});

        const glm::vec3 c0{world_m[0]};
        const glm::vec3 c1{world_m[1]};
        const glm::vec3 c2{world_m[2]};
        const float sx = std::max(glm::length(c0), 1e-4f);
        const float sy = std::max(glm::length(c1), 1e-4f);
        const float sz = std::max(glm::length(c2), 1e-4f);

        const glm::vec3 world_center = glm::vec3(world_m * glm::vec4{local_center, 1.0f});
        const glm::vec3 world_half{local_half.x * sx, local_half.y * sy, local_half.z * sz};
        const float basis[9] = {
            c0.x / sx, c0.y / sx, c0.z / sx,
            c1.x / sy, c1.y / sy, c1.z / sy,
            c2.x / sz, c2.y / sz, c2.z / sz,
        };
        irige_physics_add_obb_collider(physics_world_, &world_center.x, &world_half.x, basis);
    }

    irige_physics_rebuild_grid(physics_world_);
    colliders_dirty_ = false;
}

bool EngineRuntime::sync_audio_source(const scene::SceneNode& node) {
    if (node.type != scene::NodeType::AudioSource3D) {
        audio_engine_.prune_missing_nodes(scene_);
        return false;
    }
    if (node.audio.audio_path[0] == '\0') {
        return audio_engine_.sync_node_source(node, "");
    }
    const std::string resolved = resolve_asset_file(node.audio.audio_path);
    return audio_engine_.sync_node_source(node, resolved);
}

void EngineRuntime::sync_all_audio_sources() {
    audio_engine_.prune_missing_nodes(scene_);
    for (const scene::SceneNode& node : scene_.nodes()) {
        if (node.type == scene::NodeType::AudioSource3D) {
            sync_audio_source(node);
        }
    }
}

void EngineRuntime::sync_after_snapshot_restore(const scene::SceneSnapshot& prev) {
    const auto find_prev = [&](scene::NodeId id) noexcept -> const scene::SceneNode* {
        for (std::size_t i = 0; i < prev.count; ++i) {
            if (prev.entries[i].id == id) {
                return &prev.entries[i];
            }
        }
        return nullptr;
    };

    const auto& cur_t = scene_.terrain();
    const bool terrain_changed =
        prev.terrain.quality != cur_t.quality ||
        std::abs(prev.terrain.world_size - cur_t.world_size) > 1e-4f ||
        std::abs(prev.terrain.max_height - cur_t.max_height) > 1e-4f ||
        prev.terrain.seed != cur_t.seed ||
        prev.terrain.octaves != cur_t.octaves;
    if (terrain_changed) {
        regenerate_terrain(false);
    }

    const auto& cur_sw = scene_.swarm();
    if (prev.swarm.entity_count != cur_sw.entity_count ||
        prev.swarm.spawn_seed != cur_sw.spawn_seed) {
        respawn_swarm();
    }

    if (prev.sun.shadow_resolution != scene_.sun().shadow_resolution && hooks_.resize_shadow_map) {
        hooks_.resize_shadow_map(
            hooks_.render_user_data, static_cast<int>(scene_.sun().shadow_resolution));
    }

    for (scene::SceneNode& node : scene_.nodes()) {
        const scene::SceneNode* old = find_prev(node.id);
        if ((node.type == scene::NodeType::MeshInstance ||
             node.type == scene::NodeType::CharacterBody3D)) {
            const bool asset_changed =
                !old || std::string_view(old->asset_path) != std::string_view(node.asset_path);
            if (node.asset_path[0] != '\0' && (asset_changed || node.model_cache_idx < 0)) {
                if (hooks_.assign_node_model) {
                    hooks_.assign_node_model(hooks_.render_user_data, node, node.asset_path);
                }
            } else if (node.asset_path[0] == '\0') {
                node.model_cache_idx = -1;
            }
        }
    }

    audio_engine_.prune_missing_nodes(scene_);
    for (const scene::SceneNode& node : scene_.nodes()) {
        if (node.type != scene::NodeType::AudioSource3D) {
            continue;
        }
        const scene::SceneNode* old = find_prev(node.id);
        const bool path_changed =
            !old || old->type != scene::NodeType::AudioSource3D ||
            std::string_view(old->audio.audio_path) != std::string_view(node.audio.audio_path);
        const bool needs_load =
            node.audio.audio_path[0] != '\0' &&
            !audio_engine_.is_node_loaded(node.id) &&
            !audio_engine_.is_node_failed(node.id);
        if (path_changed || needs_load) {
            sync_audio_source(node);
        }
    }

    script_host_.prune_missing_nodes(scene_);
    for (const scene::SceneNode& node : scene_.nodes()) {
        const scene::SceneNode* old = find_prev(node.id);
        const bool script_changed =
            !old ||
            std::string_view(old->script_path) != std::string_view(node.script_path) ||
            old->script_enabled != node.script_enabled;
        if (script_changed) {
            if (node.script_path[0] != '\0') {
                script_host_.sync_node(node.id, node.script_path, node.script_enabled, false, node.active);
            } else {
                script_host_.unload_node(node.id);
            }
        }
    }

    sync_physics_colliders();
    sync_all_animations(false);
    audio_engine_.update(
        scene_,
        camera_.position,
        camera_.forward(),
        glm::vec3{0.0f, 1.0f, 0.0f});
}

void EngineRuntime::rebuild_scene_gpu_and_ecs() {
    audio_engine_.stop_all();
    regenerate_terrain(false);
    respawn_swarm();

    for (scene::SceneNode& node : scene_.nodes()) {
        node.model_cache_idx = -1;
        if ((node.type == scene::NodeType::MeshInstance || node.type == scene::NodeType::CharacterBody3D) &&
            node.asset_path[0] != '\0') {
            if (hooks_.assign_node_model) {
                hooks_.assign_node_model(hooks_.render_user_data, node, node.asset_path);
            }
        }
        if (node.type == scene::NodeType::CharacterBody3D) {
            node.character_state.position[0] = node.transform.position.x;
            node.character_state.position[1] = node.transform.position.y;
            node.character_state.position[2] = node.transform.position.z;
            node.character_state.velocity[0] = 0.0f;
            node.character_state.velocity[1] = 0.0f;
            node.character_state.velocity[2] = 0.0f;
        }
    }

    sync_physics_colliders();

    script_host_.stop_all();
    script_host_.prune_missing_nodes(scene_);
    for (const scene::SceneNode& node : scene_.nodes()) {
        if (node.script_path[0] != '\0') {
            script_host_.sync_node(node.id, node.script_path, node.script_enabled, false, node.active);
        }
    }

    if (hooks_.resize_shadow_map) {
        hooks_.resize_shadow_map(hooks_.render_user_data, static_cast<int>(scene_.sun().shadow_resolution));
    }
    scene_.sync_from_sun_to_node();
    sync_all_audio_sources();
    sync_all_animations(true);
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

void EngineRuntime::enter_play_mode() {
    if (sim_state_ == SimulationState::Playing) {
        return;
    }
    if (sim_state_ == SimulationState::Stopped) {
        scene_.sync_from_camera(camera_);
        scene_.capture_snapshot_into(camera_, play_snapshot_);
        has_play_snapshot_ = true;
        if (ecs_world_ && ecs_play_snapshot_) {
            irige_ecs_copy(ecs_play_snapshot_, ecs_world_);
        }

        sync_terrain_heightmaps();
        sync_physics_colliders();
        for (scene::SceneNode& node : scene_.nodes()) {
            if (node.type == scene::NodeType::CharacterBody3D) {
                const float gh = sample_terrain_height(
                    node.transform.position.x, node.transform.position.z);
                node.character_state.position[0] = node.transform.position.x;
                node.character_state.position[1] = node.transform.position.y;
                node.character_state.position[2] = node.transform.position.z;
                node.character_state.velocity[0] = 0.0f;
                node.character_state.velocity[1] = 0.0f;
                node.character_state.velocity[2] = 0.0f;
                node.character_state.floor_normal[0] = 0.0f;
                node.character_state.floor_normal[1] = 1.0f;
                node.character_state.floor_normal[2] = 0.0f;
                node.character_state.coyote_timer = 0.0f;
                node.character_state.is_grounded =
                    (std::abs(node.transform.position.y - gh) <= 0.35f) ? 1u : 0u;
                node.character_state.on_steep_slope = 0u;
            }
        }

        if (const scene::SceneNode* follow = find_follow_character()) {
            follow_camera_active_ = true;
            follow_yaw_deg_ = -90.0f;
            follow_pitch_deg_ = -18.0f;
            update_follow_camera_transform(*follow, 0.0f, true);
        } else {
            follow_camera_active_ = false;
        }

        audio_engine_.stop_all();
        audio_engine_.start_autoplay(scene_);
        sync_all_animations(true);
        for (const scene::SceneNode& node : scene_.nodes()) {
            if (node.type == scene::NodeType::CharacterBody3D) {
                if (AnimSlot* slot = find_anim_slot(node.id)) {
                    slot->last_auto_clip = 0;
                }
            }
        }
        script_host_.start_all(scene_);
        sim_state_ = SimulationState::Playing;
        log_message(IRIGE_LOG_INFO, "[Simulation] Play started");
    } else if (sim_state_ == SimulationState::Paused) {
        script_host_.resume_all();
        audio_engine_.resume_all();
        sim_state_ = SimulationState::Playing;
        log_message(IRIGE_LOG_INFO, "[Simulation] Resumed");
    }
}

void EngineRuntime::toggle_pause_mode() {
    if (sim_state_ == SimulationState::Playing) {
        script_host_.pause_all();
        audio_engine_.pause_all();
        sim_state_ = SimulationState::Paused;
        log_message(IRIGE_LOG_INFO, "[Simulation] Paused");
    } else if (sim_state_ == SimulationState::Paused) {
        script_host_.resume_all();
        audio_engine_.resume_all();
        sim_state_ = SimulationState::Playing;
        log_message(IRIGE_LOG_INFO, "[Simulation] Resumed");
    }
}

void EngineRuntime::stop_play_mode() {
    if (sim_state_ == SimulationState::Stopped) {
        return;
    }
    script_host_.stop_all();
    audio_engine_.stop_all();
    follow_camera_active_ = false;
    has_test_char_input_ = false;
    play_input_fwd_ = 0.0f;
    play_input_right_ = 0.0f;
    play_input_sprint_ = false;
    play_input_jump_ = false;

    if (has_play_snapshot_) {
        scene_.restore_snapshot(play_snapshot_, camera_);
        has_play_snapshot_ = false;
    }
    if (ecs_world_ && ecs_play_snapshot_) {
        irige_ecs_copy(ecs_world_, ecs_play_snapshot_);
        last_total_entities_ = irige_ecs_count(ecs_world_);
    }
    sync_terrain_heightmaps();
    sync_physics_colliders();
    for (const auto& node : scene_.nodes()) {
        script_host_.set_node_active(node.id, node.active, false, false);
    }
    sync_all_animations(true);
    sim_state_ = SimulationState::Stopped;
    log_message(IRIGE_LOG_INFO, "[Simulation] Stopped and restored edit-mode state");
}

void EngineRuntime::reload_scripts() {
    const bool is_playing = (sim_state_ == SimulationState::Playing);
    const bool is_paused = (sim_state_ == SimulationState::Paused);
    script_host_.reload_all(scene_, is_playing, is_paused);
}

scene::SceneNode* EngineRuntime::find_follow_character() noexcept {
    if (scene::SceneNode* p = scene_.find_node(scene_.player_node_id())) {
        if (p->active && p->type == scene::NodeType::CharacterBody3D && p->character.follow_camera) {
            return p;
        }
    }
    for (scene::SceneNode& node : scene_.nodes()) {
        if (node.active && node.type == scene::NodeType::CharacterBody3D && node.character.follow_camera) {
            return &node;
        }
    }
    return nullptr;
}

const scene::SceneNode* EngineRuntime::find_follow_character() const noexcept {
    if (const scene::SceneNode* p = scene_.find_node(scene_.player_node_id())) {
        if (p->active && p->type == scene::NodeType::CharacterBody3D && p->character.follow_camera) {
            return p;
        }
    }
    for (const scene::SceneNode& node : scene_.nodes()) {
        if (node.active && node.type == scene::NodeType::CharacterBody3D && node.character.follow_camera) {
            return &node;
        }
    }
    return nullptr;
}

void EngineRuntime::update_follow_camera_transform(
    const scene::SceneNode& player,
    float dt,
    bool snap_immediate) noexcept {
    const auto& ch = player.character;
    const auto& ts = scene_.terrain();

    const float yaw_rad = glm::radians(follow_yaw_deg_);
    const float pitch_rad = glm::radians(follow_pitch_deg_);
    const glm::vec3 cam_fwd = glm::normalize(glm::vec3{
        std::cos(yaw_rad) * std::cos(pitch_rad),
        std::sin(pitch_rad),
        std::sin(yaw_rad) * std::cos(pitch_rad),
    });
    const glm::vec3 flat_fwd = glm::normalize(glm::vec3{std::cos(yaw_rad), 0.0f, std::sin(yaw_rad)});
    const glm::vec3 flat_right = glm::normalize(glm::cross(flat_fwd, glm::vec3{0.0f, 1.0f, 0.0f}));

    const glm::vec3 target_pivot =
        player.transform.position +
        glm::vec3{0.0f, ch.pivot_height, 0.0f} +
        flat_right * ch.shoulder_offset;

    const glm::vec3 arm_dir = -cam_fwd;
    const float desired_arm = std::clamp(ch.arm_length, 1.5f, 24.0f);
    const float safe_arm = irige_physics_raycast_spring_arm(
        physics_world_,
        &target_pivot.x,
        &arm_dir.x,
        desired_arm,
        0.25f,
        ts.world_size,
        ts.max_height,
        ts.seed,
        ts.octaves);

    if (snap_immediate) {
        follow_pivot_pos_ = target_pivot;
        follow_current_arm_ = safe_arm;
    } else {
        const float lag_alpha = 1.0f - std::exp(-std::max(1.0f, ch.lag_speed) * std::max(dt, 0.0f));
        follow_pivot_pos_ = glm::mix(follow_pivot_pos_, target_pivot, lag_alpha);
        if (safe_arm < follow_current_arm_) {
            follow_current_arm_ = safe_arm;
        } else {
            follow_current_arm_ = glm::mix(follow_current_arm_, safe_arm, lag_alpha);
        }
    }

    glm::vec3 cam_pos = follow_pivot_pos_ + arm_dir * follow_current_arm_;
    const float ground_under_cam = sample_terrain_height(cam_pos.x, cam_pos.z) + 0.35f;
    if (cam_pos.y < ground_under_cam) {
        cam_pos.y = ground_under_cam;
    }

    camera_.position = cam_pos;
    camera_.yaw_deg = follow_yaw_deg_;
    camera_.pitch_deg = follow_pitch_deg_;
}

void EngineRuntime::orbit_follow_camera(float delta_yaw_deg, float delta_pitch_deg) noexcept {
    follow_yaw_deg_ += delta_yaw_deg;
    follow_pitch_deg_ = std::clamp(follow_pitch_deg_ - delta_pitch_deg, -72.0f, 35.0f);
}

void EngineRuntime::set_play_character_input(
    float forward,
    float right,
    bool sprint,
    bool jump_pressed) noexcept {
    play_input_fwd_ = forward;
    play_input_right_ = right;
    play_input_sprint_ = sprint;
    if (jump_pressed) {
        play_input_jump_ = true;
    }
}

void EngineRuntime::set_character_test_input(
    float forward,
    float right,
    bool sprint,
    bool jump) noexcept {
    has_test_char_input_ = true;
    test_char_fwd_ = forward;
    test_char_right_ = right;
    test_char_sprint_ = sprint;
    test_char_jump_ = jump;
}

void EngineRuntime::step(
    core::FrameTimer& timer,
    const RuntimeControlInput& ctrl,
    core::FrameProfiler* profiler) {
    if (physics_world_ && colliders_dirty_) {
        sync_physics_colliders();
    }
    sync_terrain_heightmaps();

    while (timer.consume_fixed_step()) {
        const float fdt = static_cast<float>(timer.fixed_dt());

        if (ctrl.allow_fly_camera) {
            const bool moving = (ctrl.fly_forward != 0.0f || ctrl.fly_right != 0.0f || ctrl.fly_up != 0.0f);
            camera_.move(ctrl.fly_forward, ctrl.fly_right, ctrl.fly_up, fdt, ctrl.fly_sprint);

            if (moving && camera_.clamp_to_terrain) {
                const float ground_y = sample_terrain_height(camera_.position.x, camera_.position.z);
                if (camera_.position.y < ground_y + 2.2f) {
                    camera_.position.y = ground_y + 2.2f;
                }
            }
            if (moving) {
                scene_.sync_from_camera(camera_);
            }

            if (ctrl.sun_azimuth_delta_dir != 0.0f) {
                api_set_sun_angle(this, scene_.sun().azimuth_rad + ctrl.sun_azimuth_delta_dir * 0.7f * fdt);
            }
        }

        if (sim_state_ == SimulationState::Playing) {
            const auto& ts = scene_.terrain();
            const auto& sw = scene_.swarm();
            const scene::SceneNode* swarm_node = scene_.find_node(scene_.swarm_node_id());
            const bool swarm_active = !swarm_node || swarm_node->active;

            if (swarm_active && ecs_world_) {
                core::ScopedProfilePass ecs_scope(profiler, core::ProfilePass::EcsStep);
                irige_ecs_step(
                    ecs_world_,
                    fdt,
                    ts.world_size * 0.45f,
                    sw.sim_speed,
                    ts.world_size,
                    ts.max_height,
                    ts.seed);
            }

            script_host_.update_all(fdt);

            if (physics_world_) {
                core::ScopedProfilePass phys_scope(profiler, core::ProfilePass::Physics);
                const scene::SceneNode* follow_target = find_follow_character();
                if (!follow_target && follow_camera_active_) {
                    follow_camera_active_ = false;
                }

                const float yaw_rad = glm::radians(follow_yaw_deg_);
                const glm::vec3 flat_fwd{std::cos(yaw_rad), 0.0f, std::sin(yaw_rad)};
                const glm::vec3 flat_right = glm::normalize(glm::cross(flat_fwd, glm::vec3{0.0f, 1.0f, 0.0f}));

                const float raw_fwd = has_test_char_input_ ? test_char_fwd_ : play_input_fwd_;
                const float raw_right = has_test_char_input_ ? test_char_right_ : play_input_right_;
                const bool raw_sprint = has_test_char_input_ ? test_char_sprint_ : play_input_sprint_;
                const bool raw_jump = has_test_char_input_ ? test_char_jump_ : play_input_jump_;

                glm::vec3 wish_dir = flat_fwd * raw_fwd + flat_right * raw_right;
                const float wish_len_sq = glm::dot(wish_dir, wish_dir);
                if (wish_len_sq > 1e-6f) {
                    wish_dir *= (1.0f / std::sqrt(wish_len_sq));
                }

                for (scene::SceneNode& node : scene_.nodes()) {
                    if (!node.active || node.type != scene::NodeType::CharacterBody3D) {
                        continue;
                    }
                    const bool is_controlled =
                        (follow_target && node.id == follow_target->id) ||
                        (!follow_target && node.id == scene_.player_node_id());

                    IrigeCharacterInput char_in{};
                    if (is_controlled) {
                        char_in.move_dir_xz[0] = wish_dir.x;
                        char_in.move_dir_xz[1] = wish_dir.z;
                        char_in.jump_pressed = raw_jump ? 1u : 0u;
                        char_in.sprint = raw_sprint ? 1u : 0u;
                    }
                    char_in.dt = fdt;
                    char_in.move_speed = node.character.move_speed;
                    char_in.sprint_speed = node.character.sprint_speed;
                    char_in.jump_velocity = node.character.jump_velocity;
                    char_in.gravity = node.character.gravity;
                    char_in.max_slope_deg = node.character.max_slope_deg;
                    char_in.capsule_radius = node.character.capsule_radius;
                    char_in.capsule_height = node.character.capsule_height;
                    char_in.terrain_world_size = ts.world_size;
                    char_in.terrain_max_height = ts.max_height;
                    char_in.terrain_seed = ts.seed;
                    char_in.terrain_octaves = ts.octaves;

                    node.character_state.position[0] = node.transform.position.x;
                    node.character_state.position[1] = node.transform.position.y;
                    node.character_state.position[2] = node.transform.position.z;

                    irige_physics_step_character(physics_world_, &char_in, &node.character_state);

                    node.transform.position = glm::vec3{
                        node.character_state.position[0],
                        node.character_state.position[1],
                        node.character_state.position[2],
                    };

                    if (is_controlled && wish_len_sq > 1e-4f) {
                        const float target_yaw = glm::degrees(std::atan2(wish_dir.x, wish_dir.z));
                        float diff = std::fmod(target_yaw - node.transform.rotation_deg.y, 360.0f);
                        if (diff > 180.0f) {
                            diff -= 360.0f;
                        } else if (diff < -180.0f) {
                            diff += 360.0f;
                        }
                        const float rot_alpha = 1.0f - std::exp(-12.0f * fdt);
                        node.transform.rotation_deg.y += diff * rot_alpha;
                    }
                }

                play_input_jump_ = false;
                if (has_test_char_input_) {
                    test_char_jump_ = false;
                }

                if (follow_camera_active_ && follow_target) {
                    update_follow_camera_transform(*follow_target, fdt, false);
                    scene_.sync_from_camera(camera_);
                }
            }
        }

        if (sim_state_ != SimulationState::Paused) {
            step_animations(fdt, profiler);
        }
    }

    {
        core::ScopedProfilePass audio_scope(profiler, core::ProfilePass::Audio);
        audio_engine_.update(
            scene_,
            camera_.position,
            camera_.forward(),
            glm::vec3{0.0f, 1.0f, 0.0f});
    }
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

void EngineRuntime::api_log(void* ctx, IrigeLogLevel level, const char* message) {
    if (const auto* self = static_cast<const EngineRuntime*>(ctx)) {
        self->log_message(level, message);
    }
}

IrigeNodeId EngineRuntime::api_find_node(void* ctx, const char* name) {
    const auto* self = static_cast<const EngineRuntime*>(ctx);
    if (!self || !name) {
        return scene::kInvalidNodeId;
    }
    if (const scene::SceneNode* node = self->scene_.find_node_by_name(name)) {
        return node->id;
    }
    return scene::kInvalidNodeId;
}

int EngineRuntime::api_get_node_transform(void* ctx, IrigeNodeId node_id, IrigeTransform* out_transform) {
    auto* self = static_cast<EngineRuntime*>(ctx);
    if (!self || !out_transform) {
        return 0;
    }
    if (node_id == self->scene_.camera_node_id()) {
        self->scene_.sync_from_camera(self->camera_);
    }
    const scene::SceneNode* node = self->scene_.find_node(node_id);
    if (!node) {
        return 0;
    }
    out_transform->position = {node->transform.position.x, node->transform.position.y, node->transform.position.z};
    out_transform->rotation_deg = {
        node->transform.rotation_deg.x,
        node->transform.rotation_deg.y,
        node->transform.rotation_deg.z,
    };
    out_transform->scale = {node->transform.scale.x, node->transform.scale.y, node->transform.scale.z};
    return 1;
}

int EngineRuntime::api_set_node_transform(void* ctx, IrigeNodeId node_id, const IrigeTransform* transform) {
    auto* self = static_cast<EngineRuntime*>(ctx);
    if (!self || !transform) {
        return 0;
    }
    scene::SceneNode* node = self->scene_.find_node(node_id);
    if (!node) {
        return 0;
    }
    node->transform.position = glm::vec3{transform->position.x, transform->position.y, transform->position.z};
    node->transform.rotation_deg = glm::vec3{transform->rotation_deg.x, transform->rotation_deg.y, transform->rotation_deg.z};
    node->transform.scale = glm::vec3{transform->scale.x, transform->scale.y, transform->scale.z};

    if (node_id == self->scene_.camera_node_id() && !self->follow_camera_active_) {
        self->scene_.sync_to_camera(self->camera_);
    } else if (node_id == self->scene_.sun_node_id()) {
        self->scene_.sync_to_sun_from_node();
    }
    if (node->type == scene::NodeType::MeshInstance) {
        self->colliders_dirty_ = true;
    } else if (node->type == scene::NodeType::CharacterBody3D) {
        node->character_state.position[0] = node->transform.position.x;
        node->character_state.position[1] = node->transform.position.y;
        node->character_state.position[2] = node->transform.position.z;
    }
    return 1;
}

float EngineRuntime::api_get_sun_angle(void* ctx) {
    const auto* self = static_cast<const EngineRuntime*>(ctx);
    return self ? self->scene_.sun().azimuth_rad : 0.0f;
}

void EngineRuntime::api_set_sun_angle(void* ctx, float angle_radians) {
    auto* self = static_cast<EngineRuntime*>(ctx);
    if (!self || !std::isfinite(angle_radians)) {
        return;
    }
    float wrapped = std::fmod(angle_radians, kTwoPi);
    if (wrapped < 0.0f) {
        wrapped += kTwoPi;
    }
    self->scene_.sun().azimuth_rad = wrapped;
    self->scene_.sync_from_sun_to_node();
}

std::uint32_t EngineRuntime::api_get_entity_count(void* ctx) {
    const auto* self = static_cast<const EngineRuntime*>(ctx);
    return (self && self->ecs_world_) ? irige_ecs_count(self->ecs_world_) : 0u;
}

std::uint32_t EngineRuntime::api_spawn_swarm(void* ctx, std::uint32_t count) {
    auto* self = static_cast<EngineRuntime*>(ctx);
    if (!self || !self->ecs_world_) {
        return 0u;
    }
    self->scene_.swarm().entity_count = std::min(count, static_cast<std::uint32_t>(IRIGE_ECS_MAX_ENTITIES));
    self->respawn_swarm();
    return irige_ecs_count(self->ecs_world_);
}

int EngineRuntime::api_get_character_grounded(void* ctx, IrigeNodeId node_id) {
    const auto* self = static_cast<const EngineRuntime*>(ctx);
    if (!self) {
        return 0;
    }
    const scene::SceneNode* node = self->scene_.find_node(node_id);
    if (!node || node->type != scene::NodeType::CharacterBody3D) {
        node = self->scene_.find_node(self->scene_.player_node_id());
    }
    if (!node || node->type != scene::NodeType::CharacterBody3D) {
        return 0;
    }
    return node->character_state.is_grounded != 0 ? 1 : 0;
}

int EngineRuntime::api_apply_character_impulse(void* ctx, IrigeNodeId node_id, const IrigeVec3* impulse) {
    auto* self = static_cast<EngineRuntime*>(ctx);
    if (!self || !impulse) {
        return 0;
    }
    if (!std::isfinite(impulse->x) || !std::isfinite(impulse->y) || !std::isfinite(impulse->z)) {
        return 0;
    }
    scene::SceneNode* node = self->scene_.find_node(node_id);
    if (!node || node->type != scene::NodeType::CharacterBody3D) {
        node = self->scene_.find_node(self->scene_.player_node_id());
    }
    if (!node || node->type != scene::NodeType::CharacterBody3D) {
        return 0;
    }
    node->character_state.velocity[0] += impulse->x;
    node->character_state.velocity[1] += impulse->y;
    node->character_state.velocity[2] += impulse->z;
    if (impulse->y > 0.1f) {
        node->character_state.is_grounded = 0u;
    }
    return 1;
}

int EngineRuntime::api_play_audio_node(void* ctx, std::int32_t node_id) {
    auto* self = static_cast<EngineRuntime*>(ctx);
    if (!self || node_id <= 0) {
        return 0;
    }
    const auto id = static_cast<scene::NodeId>(node_id);
    const scene::SceneNode* node = self->scene_.find_node(id);
    if (!node || !node->active || node->type != scene::NodeType::AudioSource3D) {
        return 0;
    }
    if (!self->audio_engine_.is_node_loaded(id) && !self->audio_engine_.is_node_failed(id)) {
        self->sync_audio_source(*node);
    }
    return self->audio_engine_.play_node(id) ? 1 : 0;
}

int EngineRuntime::api_stop_audio_node(void* ctx, std::int32_t node_id) {
    auto* self = static_cast<EngineRuntime*>(ctx);
    if (!self || node_id <= 0) {
        return 0;
    }
    const auto id = static_cast<scene::NodeId>(node_id);
    const scene::SceneNode* node = self->scene_.find_node(id);
    if (!node || node->type != scene::NodeType::AudioSource3D) {
        return 0;
    }
    return self->audio_engine_.stop_node(id) ? 1 : 0;
}

int EngineRuntime::api_set_audio_volume(void* ctx, std::int32_t node_id, float volume) {
    auto* self = static_cast<EngineRuntime*>(ctx);
    if (!self || node_id <= 0 || !std::isfinite(volume)) {
        return 0;
    }
    const auto id = static_cast<scene::NodeId>(node_id);
    scene::SceneNode* node = self->scene_.find_node(id);
    if (!node || node->type != scene::NodeType::AudioSource3D) {
        return 0;
    }
    const float clamped = std::clamp(volume, 0.0f, 4.0f);
    node->audio.volume = clamped;
    return self->audio_engine_.set_node_volume(id, node->active ? clamped : 0.0f) ? 1 : 0;
}

const assets::Skeleton* EngineRuntime::lookup_node_skeleton(const scene::SceneNode& node) const noexcept {
    if ((node.type == scene::NodeType::MeshInstance || node.type == scene::NodeType::CharacterBody3D) &&
        hooks_.lookup_node_skeleton) {
        return hooks_.lookup_node_skeleton(hooks_.render_user_data, node);
    }
    return nullptr;
}

EngineRuntime::AnimSlot* EngineRuntime::find_anim_slot(scene::NodeId node_id) noexcept {
    if (node_id == scene::kInvalidNodeId) {
        return nullptr;
    }
    for (auto& slot : anim_slots_) {
        if (slot.node_id == node_id) {
            return &slot;
        }
    }
    return nullptr;
}

const EngineRuntime::AnimSlot* EngineRuntime::find_anim_slot(scene::NodeId node_id) const noexcept {
    if (node_id == scene::kInvalidNodeId) {
        return nullptr;
    }
    for (const auto& slot : anim_slots_) {
        if (slot.node_id == node_id) {
            return &slot;
        }
    }
    return nullptr;
}

EngineRuntime::AnimSlot* EngineRuntime::acquire_anim_slot(scene::NodeId node_id) noexcept {
    if (node_id == scene::kInvalidNodeId) {
        return nullptr;
    }
    if (AnimSlot* existing = find_anim_slot(node_id)) {
        return existing;
    }
    for (auto& slot : anim_slots_) {
        if (slot.node_id == scene::kInvalidNodeId) {
            slot = AnimSlot{};
            slot.node_id = node_id;
            return &slot;
        }
    }
    return nullptr;
}

void EngineRuntime::clear_anim_slots() noexcept {
    for (auto& slot : anim_slots_) {
        slot = AnimSlot{};
    }
}

const animation::AnimationPlayer* EngineRuntime::find_animation_player(scene::NodeId node_id) const noexcept {
    const AnimSlot* slot = find_anim_slot(node_id);
    return (slot && slot->bound) ? &slot->player : nullptr;
}

std::span<const glm::mat4> EngineRuntime::node_skin_matrices(scene::NodeId node_id) const noexcept {
    const AnimSlot* slot = find_anim_slot(node_id);
    return (slot && slot->bound) ? slot->player.skin_matrices() : std::span<const glm::mat4>{};
}

void EngineRuntime::sync_node_animation(scene::SceneNode& node) noexcept {
    const assets::Skeleton* skel = lookup_node_skeleton(node);
    AnimSlot* slot = find_anim_slot(node.id);
    if (!skel || skel->empty()) {
        if (slot) {
            *slot = AnimSlot{};
        }
        return;
    }
    if (!slot) {
        slot = acquire_anim_slot(node.id);
        if (!slot) {
            return;
        }
    }
    const bool need_reset = !slot->bound || slot->last_model_cache_idx != node.model_cache_idx;
    if (need_reset) {
        slot->bound = true;
        slot->last_model_cache_idx = node.model_cache_idx;
        slot->last_auto_clip = -1;
        slot->player.reset_to_bind(skel);
        if (!skel->clips.empty()) {
            const int max_clip = static_cast<int>(skel->clips.size()) - 1;
            node.animation.clip_index = std::clamp(node.animation.clip_index, 0, max_clip);
            slot->player.play_clip(node.animation.clip_index, true);
        }
    }
    slot->player.set_looping(node.animation.looping);
    slot->player.set_playing(node.animation.playing);
    slot->player.set_playback_speed(node.animation.playback_speed);
    slot->player.evaluate_pose(skel);
}

void EngineRuntime::sync_all_animations(bool reset_pose) noexcept {
    for (auto& slot : anim_slots_) {
        if (slot.node_id == scene::kInvalidNodeId) {
            continue;
        }
        const scene::SceneNode* node = scene_.find_node(slot.node_id);
        const assets::Skeleton* skel = node ? lookup_node_skeleton(*node) : nullptr;
        if (!node || !skel || skel->empty()) {
            slot = AnimSlot{};
        } else if (reset_pose) {
            slot.bound = false;
        }
    }

    for (scene::SceneNode& node : scene_.nodes()) {
        if (node.type == scene::NodeType::MeshInstance ||
            node.type == scene::NodeType::CharacterBody3D) {
            sync_node_animation(node);
        }
    }
}

bool EngineRuntime::play_node_animation(scene::NodeId node_id, int clip_index, float crossfade_sec) noexcept {
    scene::SceneNode* node = scene_.find_node(node_id);
    if (!node || !node->active) {
        return false;
    }
    const assets::Skeleton* skel = lookup_node_skeleton(*node);
    if (!skel || skel->empty() || clip_index < 0 ||
        clip_index >= static_cast<int>(skel->clips.size())) {
        return false;
    }
    AnimSlot* slot = acquire_anim_slot(node_id);
    if (!slot) {
        return false;
    }
    if (!slot->bound || slot->last_model_cache_idx != node->model_cache_idx) {
        slot->bound = true;
        slot->last_model_cache_idx = node->model_cache_idx;
        slot->player.reset_to_bind(skel);
    }

    const float safe_blend = std::isfinite(crossfade_sec)
        ? std::clamp(crossfade_sec, 0.0f, 5.0f)
        : 0.0f;
    node->animation.clip_index = clip_index;
    node->animation.playing = true;
    if (node->type == scene::NodeType::CharacterBody3D && skel->clips.size() >= 2u) {
        const float vx = node->character_state.velocity[0];
        const float vz = node->character_state.velocity[2];
        const float horiz_speed = std::sqrt(vx * vx + vz * vz);
        slot->last_auto_clip = (horiz_speed > 0.35f) ? 1 : 0;
    }

    if (safe_blend > 1e-4f) {
        slot->player.crossfade_to(clip_index, safe_blend);
    } else {
        slot->player.play_clip(clip_index, true);
    }
    slot->player.set_looping(node->animation.looping);
    slot->player.set_playing(true);
    slot->player.set_playback_speed(node->animation.playback_speed);
    slot->player.evaluate_pose(skel);
    return true;
}

bool EngineRuntime::set_node_animation_time(scene::NodeId node_id, float time_sec) noexcept {
    scene::SceneNode* node = scene_.find_node(node_id);
    if (!node) {
        return false;
    }
    const assets::Skeleton* skel = lookup_node_skeleton(*node);
    if (!skel || skel->empty()) {
        return false;
    }
    AnimSlot* slot = acquire_anim_slot(node_id);
    if (!slot) {
        return false;
    }
    if (!slot->bound || slot->last_model_cache_idx != node->model_cache_idx) {
        slot->bound = true;
        slot->last_model_cache_idx = node->model_cache_idx;
        slot->player.reset_to_bind(skel);
        if (!skel->clips.empty()) {
            const int max_clip = static_cast<int>(skel->clips.size()) - 1;
            node->animation.clip_index = std::clamp(node->animation.clip_index, 0, max_clip);
            slot->player.play_clip(node->animation.clip_index, true);
        }
    }
    slot->player.set_looping(node->animation.looping);
    slot->player.set_playback_speed(node->animation.playback_speed);
    slot->player.set_time(skel, time_sec);
    return true;
}

void EngineRuntime::step_animations(float dt, core::FrameProfiler* profiler) noexcept {
    core::ScopedProfilePass anim_scope(profiler, core::ProfilePass::Animation);
    const bool in_play = (sim_state_ == SimulationState::Playing);
    for (scene::SceneNode& node : scene_.nodes()) {
        if (!node.active ||
            (node.type != scene::NodeType::MeshInstance &&
             node.type != scene::NodeType::CharacterBody3D)) {
            continue;
        }
        const assets::Skeleton* skel = lookup_node_skeleton(node);
        if (!skel || skel->empty()) {
            continue;
        }
        AnimSlot* slot = acquire_anim_slot(node.id);
        if (!slot) {
            continue;
        }
        if (!slot->bound || slot->last_model_cache_idx != node.model_cache_idx) {
            slot->bound = true;
            slot->last_model_cache_idx = node.model_cache_idx;
            slot->last_auto_clip = (in_play && node.type == scene::NodeType::CharacterBody3D &&
                                    skel->clips.size() >= 2u)
                ? 0
                : -1;
            slot->player.reset_to_bind(skel);
            if (!skel->clips.empty()) {
                const int max_clip = static_cast<int>(skel->clips.size()) - 1;
                node.animation.clip_index = std::clamp(node.animation.clip_index, 0, max_clip);
                slot->player.play_clip(node.animation.clip_index, true);
            }
        }

        if (in_play && node.type == scene::NodeType::CharacterBody3D && skel->clips.size() >= 2u) {
            const float vx = node.character_state.velocity[0];
            const float vz = node.character_state.velocity[2];
            const float horiz_speed = std::sqrt(vx * vx + vz * vz);
            const int desired_clip = (horiz_speed > 0.35f) ? 1 : 0;
            if (slot->last_auto_clip < 0) {
                slot->last_auto_clip = desired_clip;
            } else if (desired_clip != slot->last_auto_clip) {
                const float blend_sec = std::clamp(node.animation.crossfade_duration, 0.0f, 1.0f);
                if (blend_sec > 1e-4f) {
                    slot->player.crossfade_to(desired_clip, blend_sec);
                } else {
                    slot->player.play_clip(desired_clip, true);
                }
                node.animation.clip_index = desired_clip;
                node.animation.playing = true;
                slot->last_auto_clip = desired_clip;
            }
        }

        slot->player.set_looping(node.animation.looping);
        slot->player.set_playing(node.animation.playing);
        slot->player.set_playback_speed(node.animation.playback_speed);
        slot->player.step(skel, dt);
        node.animation.playing = slot->player.is_playing();
    }
}

int EngineRuntime::api_play_animation(
    void* ctx,
    std::int32_t node_id,
    std::int32_t clip_index,
    float crossfade_sec) {
    auto* self = static_cast<EngineRuntime*>(ctx);
    if (!self || node_id <= 0 || clip_index < 0 || !std::isfinite(crossfade_sec)) {
        return 0;
    }
    return self->play_node_animation(static_cast<scene::NodeId>(node_id), clip_index, crossfade_sec) ? 1 : 0;
}

}  // namespace irige::runtime
