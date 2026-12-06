#include "tests/test_harness.hpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <glm/glm.hpp>

#include "core/arena.hpp"
#include "editor/console_log.hpp"
#include "scene/camera.hpp"
#include "scene/scene.hpp"
#include "scene/scene_serializer.hpp"
#include "world/terrain.hpp"

namespace irige::tests {

int test_arena_and_console() {
    irige::core::LinearArena arena(4096);
    IRIGE_CHECK(arena.capacity_bytes() == 4096);
    IRIGE_CHECK(arena.used_bytes() == 0);

    auto empty_span = arena.alloc_array<float>(0);
    IRIGE_CHECK(empty_span.empty());
    IRIGE_CHECK(arena.used_bytes() == 0);

    void* p1 = arena.alloc_bytes(13, 64);
    IRIGE_CHECK(p1 != nullptr);
    IRIGE_CHECK(reinterpret_cast<std::uintptr_t>(p1) % 64 == 0);

    auto arr = arena.alloc_array<glm::mat4>(4);
    IRIGE_CHECK(arr.size() == 4);
    IRIGE_CHECK(reinterpret_cast<std::uintptr_t>(arr.data()) % alignof(glm::mat4) == 0);

    const std::size_t peak = arena.peak_bytes();
    IRIGE_CHECK(peak >= 4 * sizeof(glm::mat4));
    arena.reset();
    IRIGE_CHECK(arena.used_bytes() == 0);
    IRIGE_CHECK(arena.peak_bytes() == peak);

    irige::editor::ConsoleLog console;
    const std::size_t overflow_count = irige::editor::ConsoleLog::kCapacity + 25;
    for (std::size_t i = 0; i < overflow_count; ++i) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "msg_%zu", i);
        console.push(IRIGE_LOG_INFO, static_cast<double>(i), buf, false);
    }
    IRIGE_CHECK(console.count() == irige::editor::ConsoleLog::kCapacity);
    IRIGE_CHECK(console.sequence() == overflow_count);
    IRIGE_CHECK(std::string_view(console.at(0).message) == "msg_25");
    IRIGE_CHECK(std::string_view(console.at(console.count() - 1).message) == "msg_536");

    const std::uint64_t seq_before = console.sequence();
    console.push(IRIGE_LOG_WARN, 600.0, "msg_after_full", false);
    IRIGE_CHECK(console.count() == irige::editor::ConsoleLog::kCapacity);
    IRIGE_CHECK(console.sequence() == seq_before + 1);

    console.clear();
    IRIGE_CHECK(console.count() == 0);
    IRIGE_CHECK(console.sequence() == seq_before + 2);

    std::cout << "[PASS] test_arena_and_console\n";
    return 0;
}

int test_scene_hierarchy_and_terrain_clamping() {
    irige::scene::Scene scene;
    irige::scene::Camera cam;
    scene.sync_to_camera(cam);

    IRIGE_CHECK(scene.node_count() == 8);
    IRIGE_CHECK(scene.find_node_by_name("Root") != nullptr);
    IRIGE_CHECK(scene.find_node_by_name("MainCamera") != nullptr);
    IRIGE_CHECK(scene.find_node_by_name("SunLight") != nullptr);
    IRIGE_CHECK(scene.find_node_by_name("Terrain") != nullptr);
    IRIGE_CHECK(scene.find_node_by_name("EntitySwarm") != nullptr);
    IRIGE_CHECK(scene.find_node_by_name("SamplePillar") != nullptr);
    IRIGE_CHECK(scene.find_node_by_name("Player") != nullptr);
    IRIGE_CHECK(scene.find_node_by_name("BeaconAudio") != nullptr);

    IRIGE_CHECK(!scene.remove_node(scene.root_id()));
    IRIGE_CHECK(!scene.remove_node(scene.camera_node_id()));
    IRIGE_CHECK(!scene.remove_node(scene.sun_node_id()));
    IRIGE_CHECK(!scene.remove_node(scene.terrain_node_id()));
    IRIGE_CHECK(!scene.remove_node(scene.swarm_node_id()));
    IRIGE_CHECK(scene.add_node("SecondRoot", irige::scene::NodeType::Root) == irige::scene::kInvalidNodeId);
    IRIGE_CHECK(scene.node_count() == 8);

    const auto orphan = scene.add_node("FallbackChild", irige::scene::NodeType::Empty, 999999ull);
    IRIGE_CHECK(orphan != irige::scene::kInvalidNodeId);
    IRIGE_CHECK(scene.find_node(orphan)->parent_id == scene.root_id());
    IRIGE_CHECK(scene.remove_node(orphan));

    const auto parent = scene.add_node("PropGroup", irige::scene::NodeType::Empty, scene.root_id());
    const auto child = scene.add_node("PropChild", irige::scene::NodeType::Empty, parent);
    IRIGE_CHECK(parent != irige::scene::kInvalidNodeId);
    IRIGE_CHECK(child != irige::scene::kInvalidNodeId);
    IRIGE_CHECK(scene.node_count() == 10);

    IRIGE_CHECK(scene.remove_node(parent));
    IRIGE_CHECK(scene.node_count() == 8);
    IRIGE_CHECK(scene.find_node(parent) == nullptr);
    IRIGE_CHECK(scene.find_node(child) == nullptr);

    auto* root = scene.find_node(scene.root_id());
    auto* terrain = scene.find_node(scene.terrain_node_id());
    IRIGE_CHECK(root != nullptr && terrain != nullptr);
    root->transform.position = glm::vec3{10.0f, 5.0f, -3.0f};
    terrain->transform.position = glm::vec3{2.0f, 1.0f, 4.0f};
    const glm::mat4 terrain_world = scene.world_matrix(scene.terrain_node_id());
    IRIGE_CHECK(std::abs(terrain_world[3][0] - 12.0f) < 1e-4f);
    IRIGE_CHECK(std::abs(terrain_world[3][1] - 6.0f) < 1e-4f);
    IRIGE_CHECK(std::abs(terrain_world[3][2] - 1.0f) < 1e-4f);
    root->transform.position = glm::vec3{0.0f};
    terrain->transform.position = glm::vec3{0.0f};

    auto* sun_node = scene.find_node(scene.sun_node_id());
    IRIGE_CHECK(sun_node != nullptr);
    sun_node->transform.rotation_deg = glm::vec3{-45.0f, 90.0f, 0.0f};
    scene.sync_to_sun_from_node();
    IRIGE_CHECK(std::abs(scene.sun().elevation_deg - 45.0f) < 1e-4f);
    IRIGE_CHECK(std::abs(scene.sun().azimuth_rad - glm::radians(90.0f)) < 1e-4f);
    scene.sun().elevation_deg = 24.0f;
    scene.sun().azimuth_rad = 0.55f;
    scene.sync_from_sun_to_node();

    const auto extra_a = scene.add_node("ExtraA", irige::scene::NodeType::Empty, scene.root_id());
    const auto extra_b = scene.add_node("ExtraB", irige::scene::NodeType::Empty, scene.root_id());
    scene.find_node(extra_b)->transform.position = glm::vec3{7.0f, 8.0f, 9.0f};
    const auto snap = scene.capture_snapshot(cam);
    IRIGE_CHECK(scene.remove_node(extra_a));
    scene.find_node(extra_b)->transform.position = glm::vec3{99.0f, 99.0f, 99.0f};
    scene.find_node(extra_b)->active = false;
    cam.position.y += 25.0f;
    cam.fov_deg = 78.0f;
    scene.sun().azimuth_rad = 2.4f;
    scene.sun().cast_shadows = false;
    scene.sun().shadow_resolution = 1024u;
    scene.sun().shadow_radius = 250.0f;
    scene.sun().shadow_bias = 0.009f;
    scene.find_node(scene.sample_pillar_node_id())->albedo_tint = glm::vec3{0.2f, 0.3f, 0.4f};
    scene.find_node(scene.sample_pillar_node_id())->cast_shadows = false;
    scene.swarm().entity_count = 1234u;
    scene.swarm().frustum_culling = false;
    scene.swarm().sim_speed = 2.5f;
    scene.sync_from_camera(cam);
    scene.restore_snapshot(snap, cam);
    IRIGE_CHECK(std::abs(cam.position.y - 38.0f) < 1e-4f);
    IRIGE_CHECK(std::abs(cam.fov_deg - 55.0f) < 1e-4f);
    IRIGE_CHECK(std::abs(scene.sun().azimuth_rad - 0.55f) < 1e-4f);
    IRIGE_CHECK(scene.sun().cast_shadows);
    IRIGE_CHECK(scene.sun().shadow_resolution == 2048u);
    IRIGE_CHECK(std::abs(scene.sun().shadow_radius - 120.0f) < 1e-4f);
    IRIGE_CHECK(std::abs(scene.sun().shadow_bias - 0.0015f) < 1e-6f);
    IRIGE_CHECK(scene.find_node(scene.sample_pillar_node_id())->cast_shadows);
    IRIGE_CHECK(std::abs(scene.find_node(scene.sample_pillar_node_id())->albedo_tint.x - 1.0f) < 1e-5f);
    IRIGE_CHECK(scene.swarm().entity_count == 10000u);
    IRIGE_CHECK(scene.swarm().frustum_culling);
    IRIGE_CHECK(std::abs(scene.swarm().sim_speed - 1.0f) < 1e-6f);
    IRIGE_CHECK(std::abs(scene.find_node(extra_b)->transform.position.x - 7.0f) < 1e-4f);
    IRIGE_CHECK(scene.find_node(extra_b)->active);
    IRIGE_CHECK(scene.remove_node(extra_b));

    irige::world::HighlandConfig bad_cfg{};
    bad_cfg.grid_size = 16;
    bad_cfg.world_size = 0.0f;
    bad_cfg.max_height = -10.0f;
    bad_cfg.octaves = 0;
    const auto safe_mesh = irige::world::generate_highland_terrain(bad_cfg);
    IRIGE_CHECK(!safe_mesh.vertices.empty());
    for (const auto& v : safe_mesh.vertices) {
        IRIGE_CHECK(std::isfinite(v.position.y));
        IRIGE_CHECK(std::isfinite(v.normal.x) && std::isfinite(v.normal.y) && std::isfinite(v.normal.z));
    }

    std::cout << "[PASS] test_scene_hierarchy_and_terrain_clamping\n";
    return 0;
}

int test_scene_serialization(const std::filesystem::path& project_root) {
    namespace fs = std::filesystem;
    std::error_code ec;

    const irige::scene::Transform src_xf{
        {4.5f, 12.25f, -9.0f},
        {22.0f, -45.0f, 15.0f},
        {1.5f, 2.75f, 0.8f},
    };
    const irige::scene::Transform dst_xf = irige::scene::Transform::from_matrix(src_xf.matrix());
    IRIGE_CHECK(glm::length(dst_xf.position - src_xf.position) < 1e-4f);
    IRIGE_CHECK(glm::length(dst_xf.rotation_deg - src_xf.rotation_deg) < 1e-3f);
    IRIGE_CHECK(glm::length(dst_xf.scale - src_xf.scale) < 1e-4f);

    const irige::scene::Transform parent_xf{{10.0f, 4.0f, -6.0f}, {0.0f, 35.0f, 0.0f}, {1.0f, 1.0f, 1.0f}};
    const irige::scene::Transform child_local_expected{{2.0f, 3.0f, -1.5f}, {12.0f, -20.0f, 8.0f}, {1.2f, 0.9f, 1.4f}};
    const glm::mat4 combined_world = parent_xf.matrix() * child_local_expected.matrix();
    const irige::scene::Transform child_recovered =
        irige::scene::Transform::from_matrix(glm::inverse(parent_xf.matrix()) * combined_world);
    IRIGE_CHECK(glm::length(child_recovered.position - child_local_expected.position) < 1e-4f);
    IRIGE_CHECK(glm::length(child_recovered.rotation_deg - child_local_expected.rotation_deg) < 1e-3f);
    IRIGE_CHECK(glm::length(child_recovered.scale - child_local_expected.scale) < 1e-4f);

    irige::scene::Scene src_scene;
    src_scene.reset_default(irige::rhi::QualityPreset::High);
    irige::scene::Camera src_cam;
    src_cam.position = glm::vec3{14.0f, 52.0f, 75.0f};
    src_cam.yaw_deg = -72.0f;
    src_cam.pitch_deg = -25.0f;
    src_cam.fov_deg = 62.0f;
    src_cam.move_speed = 42.0f;
    src_cam.clamp_to_terrain = false;

    auto& sun = src_scene.sun();
    sun.azimuth_rad = 1.85f;
    sun.elevation_deg = 41.5f;
    sun.intensity = 4.6f;
    sun.color = glm::vec3{0.92f, 0.85f, 0.72f};
    sun.fog_density = 0.0028f;
    sun.cast_shadows = false;
    sun.shadow_resolution = 4096u;
    sun.shadow_radius = 185.0f;
    sun.shadow_bias = 0.0024f;

    auto& ts = src_scene.terrain();
    ts.world_size = 440.0f;
    ts.max_height = 64.0f;
    ts.seed = 777u;
    ts.octaves = 6u;

    auto& sw = src_scene.swarm();
    sw.entity_count = 4096u;
    sw.frustum_culling = false;
    sw.sim_speed = 1.85f;
    sw.spawn_seed = 909u;

    auto* pillar = src_scene.find_node(src_scene.sample_pillar_node_id());
    IRIGE_CHECK(pillar != nullptr);
    pillar->transform = src_xf;
    pillar->albedo_tint = glm::vec3{0.8f, 0.6f, 0.4f};
    pillar->metallic_scale = 0.45f;
    pillar->roughness_scale = 1.35f;
    pillar->cast_shadows = false;
    irige::scene::Scene::set_node_script(*pillar, "scripts/custom path.so");

    auto* player = src_scene.find_node(src_scene.player_node_id());
    IRIGE_CHECK(player != nullptr);
    player->character.capsule_radius = 0.55f;
    player->character.move_speed = 9.25f;
    player->character.arm_length = 7.5f;
    player->character.shoulder_offset = 0.75f;
    player->character.follow_camera = false;
    player->albedo_tint = glm::vec3{0.35f, 0.80f, 0.65f};
    player->animation.clip_index = 1;
    player->animation.playback_speed = 1.65f;
    player->animation.crossfade_duration = 0.35f;
    player->animation.looping = false;
    player->animation.playing = false;

    const irige::scene::NodeId child_id = src_scene.add_node(
        "PillarChild", irige::scene::NodeType::Empty, pillar->id);
    IRIGE_CHECK(child_id != irige::scene::kInvalidNodeId);
    auto* child = src_scene.find_node(child_id);
    IRIGE_CHECK(child != nullptr);
    child->active = false;
    child->transform.position = glm::vec3{1.0f, 3.0f, -2.0f};

    const irige::scene::NodeId ambient_audio_id = src_scene.add_node(
        "AmbientAudio", irige::scene::NodeType::AudioSource3D, src_scene.root_id());
    IRIGE_CHECK(ambient_audio_id != irige::scene::kInvalidNodeId);
    auto* ambient_audio = src_scene.find_node(ambient_audio_id);
    IRIGE_CHECK(ambient_audio != nullptr);
    irige::scene::Scene::set_node_audio(*ambient_audio, "assets/audio/ambient_pad.wav");
    ambient_audio->audio.volume = 0.65f;
    ambient_audio->audio.pitch = 1.15f;
    ambient_audio->audio.min_distance = 5.0f;
    ambient_audio->audio.max_distance = 80.0f;
    ambient_audio->audio.spatialized = false;
    ambient_audio->audio.looping = true;
    ambient_audio->audio.autoplay = false;

    const fs::path tmp_scene = fs::temp_directory_path(ec) / "irige_roundtrip_test.irige";
    fs::remove(tmp_scene, ec);
    std::string ser_err;
    IRIGE_CHECK(irige::scene::SceneSerializer::save(tmp_scene, src_scene, src_cam, ser_err));

    irige::scene::Scene dst_scene;
    irige::scene::Camera dst_cam;
    IRIGE_CHECK(irige::scene::SceneSerializer::load(tmp_scene, dst_scene, dst_cam, ser_err));
    IRIGE_CHECK(dst_scene.node_count() == 10u);
    IRIGE_CHECK(glm::length(dst_cam.position - src_cam.position) < 1e-4f);
    IRIGE_CHECK(std::abs(dst_cam.fov_deg - 62.0f) < 1e-4f);
    IRIGE_CHECK(!dst_cam.clamp_to_terrain);

    IRIGE_CHECK(dst_scene.sun().shadow_resolution == 4096u);
    IRIGE_CHECK(std::abs(dst_scene.sun().shadow_radius - 185.0f) < 1e-3f);
    IRIGE_CHECK(!dst_scene.sun().cast_shadows);
    IRIGE_CHECK(dst_scene.terrain().quality == irige::rhi::QualityPreset::High);
    IRIGE_CHECK(dst_scene.terrain().seed == 777u);
    IRIGE_CHECK(dst_scene.terrain().octaves == 6u);
    IRIGE_CHECK(dst_scene.swarm().entity_count == 4096u);
    IRIGE_CHECK(!dst_scene.swarm().frustum_culling);
    IRIGE_CHECK(std::abs(dst_scene.swarm().sim_speed - 1.85f) < 1e-4f);

    const auto* dst_pillar = dst_scene.find_node(dst_scene.sample_pillar_node_id());
    const auto* dst_child = dst_scene.find_node_by_name("PillarChild");
    const auto* dst_player = dst_scene.find_node(dst_scene.player_node_id());
    IRIGE_CHECK(dst_pillar != nullptr && dst_child != nullptr && dst_player != nullptr);
    IRIGE_CHECK(dst_child->parent_id == dst_pillar->id);
    IRIGE_CHECK(!dst_child->active);
    IRIGE_CHECK(std::string_view(dst_pillar->script_path) == "scripts/custom path.so");
    IRIGE_CHECK(std::abs(dst_pillar->metallic_scale - 0.45f) < 1e-4f);
    IRIGE_CHECK(!dst_pillar->cast_shadows);
    IRIGE_CHECK(std::abs(dst_player->character.capsule_radius - 0.55f) < 1e-4f);
    IRIGE_CHECK(std::abs(dst_player->character.move_speed - 9.25f) < 1e-4f);
    IRIGE_CHECK(std::abs(dst_player->character.arm_length - 7.5f) < 1e-4f);
    IRIGE_CHECK(std::abs(dst_player->character.shoulder_offset - 0.75f) < 1e-4f);
    IRIGE_CHECK(!dst_player->character.follow_camera);
    IRIGE_CHECK(std::abs(dst_player->albedo_tint.x - 0.35f) < 1e-4f);
    IRIGE_CHECK(std::string_view(dst_player->asset_path) == "assets/models/sample_character.glb");
    IRIGE_CHECK(dst_player->animation.clip_index == 1);
    IRIGE_CHECK(std::abs(dst_player->animation.playback_speed - 1.65f) < 1e-4f);
    IRIGE_CHECK(std::abs(dst_player->animation.crossfade_duration - 0.35f) < 1e-4f);
    IRIGE_CHECK(!dst_player->animation.looping);
    IRIGE_CHECK(!dst_player->animation.playing);

    const auto* dst_beacon = dst_scene.find_node(dst_scene.beacon_audio_node_id());
    const auto* dst_ambient = dst_scene.find_node_by_name("AmbientAudio");
    IRIGE_CHECK(dst_beacon != nullptr && dst_ambient != nullptr);
    IRIGE_CHECK(std::string_view(dst_beacon->audio.audio_path) == "assets/audio/beacon_chime.wav");
    IRIGE_CHECK(dst_beacon->audio.spatialized && dst_beacon->audio.looping && dst_beacon->audio.autoplay);
    IRIGE_CHECK(std::string_view(dst_ambient->audio.audio_path) == "assets/audio/ambient_pad.wav");
    IRIGE_CHECK(std::abs(dst_ambient->audio.volume - 0.65f) < 1e-4f);
    IRIGE_CHECK(std::abs(dst_ambient->audio.pitch - 1.15f) < 1e-4f);
    IRIGE_CHECK(std::abs(dst_ambient->audio.max_distance - 80.0f) < 1e-3f);
    IRIGE_CHECK(!dst_ambient->audio.spatialized && dst_ambient->audio.looping && !dst_ambient->audio.autoplay);

    irige::scene::Scene default_scene;
    irige::scene::Camera default_cam;
    IRIGE_CHECK(irige::scene::SceneSerializer::load(
        project_root / "assets" / "scenes" / "default.irige", default_scene, default_cam, ser_err));
    IRIGE_CHECK(default_scene.node_count() == 8u);
    IRIGE_CHECK(default_scene.find_node(default_scene.player_node_id()) != nullptr);
    IRIGE_CHECK(default_scene.find_node(default_scene.beacon_audio_node_id()) != nullptr);

    irige::scene::Scene legacy_scene;
    irige::scene::Camera legacy_cam;
    const char* legacy_text =
        "[irige_scene format=1]\n"
        "[node name=\"Root\" type=\"Root\" parent=\"\"]\n"
        "[node name=\"MainCamera\" type=\"Camera3D\" parent=\"Root\"]\n"
        "[node name=\"SunLight\" type=\"SunLight\" parent=\"Root\"]\n"
        "[node name=\"Terrain\" type=\"Terrain\" parent=\"Root\"]\n";
    IRIGE_CHECK(irige::scene::SceneSerializer::deserialize_from_string(
        legacy_text, legacy_scene, legacy_cam, ser_err));
    IRIGE_CHECK(legacy_scene.node_count() == 4u);
    IRIGE_CHECK(legacy_scene.player_node_id() == irige::scene::kInvalidNodeId);
    IRIGE_CHECK(legacy_scene.beacon_audio_node_id() == irige::scene::kInvalidNodeId);

    IRIGE_CHECK(!irige::scene::SceneSerializer::load(
        fs::temp_directory_path(ec) / "missing_nonexistent_scene.irige", dst_scene, dst_cam, ser_err));
    IRIGE_CHECK(!ser_err.empty());
    IRIGE_CHECK(dst_scene.node_count() == 10u);

    IRIGE_CHECK(!irige::scene::SceneSerializer::deserialize_from_string(
        "[irige_scene format=99]\n[node name=\"Root\" type=\"Root\" parent=\"\"]\n",
        dst_scene, dst_cam, ser_err));
    IRIGE_CHECK(!ser_err.empty());
    IRIGE_CHECK(dst_scene.node_count() == 10u);

    fs::remove(tmp_scene, ec);
    std::cout << "[PASS] test_scene_serialization\n";
    return 0;
}

}  // namespace irige::tests
