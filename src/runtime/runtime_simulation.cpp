#include "runtime/engine_runtime.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "world/terrain.hpp"

namespace irige::runtime {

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

}  // namespace irige::runtime
