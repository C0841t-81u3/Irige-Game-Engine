#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <new>
#include <string>
#include <thread>
#include <vector>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>

#include "animation/animation_player.hpp"
#include "assets/asset_streamer.hpp"
#include "assets/gltf_importer.hpp"
#include "assets/skeleton.hpp"
#include "audio/audio_engine.hpp"
#include "core/arena.hpp"
#include "core/profiler.hpp"
#include "core/timer.hpp"
#include "editor/console_log.hpp"
#include "editor/editor_app.hpp"
#include "editor/game_exporter.hpp"
#include "editor/project_manager.hpp"
#include "editor/undo_stack.hpp"
#include "irige/c_api.h"
#include "irige/script_api.h"
#include "rhi/bone_palette_buffer.hpp"
#include "rhi/framebuffer.hpp"
#include "rhi/gl_loader.hpp"
#include "rhi/instanced_pass.hpp"
#include "rhi/mesh_library.hpp"
#include "rhi/mesh_pass.hpp"
#include "rhi/render_pipeline.hpp"
#include "rhi/renderer.hpp"
#include "rhi/shadow_pass.hpp"
#include "rhi/texture.hpp"
#include "runtime/engine_runtime.hpp"
#include "scene/camera.hpp"
#include "scene/picking.hpp"
#include "scene/project_manifest.hpp"
#include "scene/scene.hpp"
#include "scene/scene_serializer.hpp"
#include "scripting/native_script_host.hpp"
#include "world/terrain.hpp"

#if defined(__SANITIZE_ADDRESS__)
#  define IRIGE_ASAN_ACTIVE 1
#elif defined(__has_feature)
#  if __has_feature(address_sanitizer)
#    define IRIGE_ASAN_ACTIVE 1
#  else
#    define IRIGE_ASAN_ACTIVE 0
#  endif
#else
#  define IRIGE_ASAN_ACTIVE 0
#endif

namespace {

std::atomic<bool> g_track_allocs{false};
std::atomic<std::size_t> g_cpp_new_allocs{0};
std::atomic<std::size_t> g_imgui_allocs{0};

void* test_imgui_alloc(size_t sz, void*) {
    if (g_track_allocs.load(std::memory_order_relaxed)) {
        g_imgui_allocs.fetch_add(1, std::memory_order_relaxed);
    }
    return std::malloc(sz == 0 ? 1 : sz);
}

void test_imgui_free(void* ptr, void*) {
    std::free(ptr);
}

}  // namespace

#if !IRIGE_ASAN_ACTIVE
#  if defined(__GNUC__) || defined(__clang__)
#    define IRIGE_TEST_NOINLINE __attribute__((noinline))
#  else
#    define IRIGE_TEST_NOINLINE
#  endif

IRIGE_TEST_NOINLINE void* operator new(std::size_t size) {
    if (g_track_allocs.load(std::memory_order_relaxed)) {
        g_cpp_new_allocs.fetch_add(1, std::memory_order_relaxed);
    }
    if (void* ptr = std::malloc(size == 0 ? 1 : size)) {
        return ptr;
    }
    throw std::bad_alloc();
}

IRIGE_TEST_NOINLINE void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    if (g_track_allocs.load(std::memory_order_relaxed)) {
        g_cpp_new_allocs.fetch_add(1, std::memory_order_relaxed);
    }
    return std::malloc(size == 0 ? 1 : size);
}

IRIGE_TEST_NOINLINE void operator delete(void* ptr) noexcept {
    std::free(ptr);
}

IRIGE_TEST_NOINLINE void operator delete(void* ptr, std::size_t) noexcept {
    std::free(ptr);
}

IRIGE_TEST_NOINLINE void operator delete(void* ptr, const std::nothrow_t&) noexcept {
    std::free(ptr);
}
#endif

namespace {

#define IRIGE_CHECK(cond)                                                                                \
    do {                                                                                                 \
        if (!(cond)) {                                                                                   \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " (" << #cond << ")\n";             \
            return 1;                                                                                    \
        }                                                                                                \
    } while (false)

struct TestScriptContext {
    irige::scene::Scene* scene{nullptr};
    irige::scene::Camera* camera{nullptr};
    irige::editor::ConsoleLog* console{nullptr};
};

void test_api_log(void* ctx, IrigeLogLevel level, const char* msg) {
    if (auto* tc = static_cast<TestScriptContext*>(ctx)) {
        if (tc->console && msg) {
            tc->console->push(level, 0.0, msg, false);
        }
    }
}

IrigeNodeId test_api_find_node(void* ctx, const char* name) {
    auto* tc = static_cast<TestScriptContext*>(ctx);
    if (!tc || !tc->scene || !name) {
        return irige::scene::kInvalidNodeId;
    }
    if (const auto* node = tc->scene->find_node_by_name(name)) {
        return node->id;
    }
    return irige::scene::kInvalidNodeId;
}

int test_api_get_transform(void* ctx, IrigeNodeId node_id, IrigeTransform* out_xform) {
    auto* tc = static_cast<TestScriptContext*>(ctx);
    if (!tc || !tc->scene || !out_xform) {
        return 0;
    }
    if (tc->camera && node_id == tc->scene->camera_node_id()) {
        tc->scene->sync_from_camera(*tc->camera);
    }
    const auto* node = tc->scene->find_node(node_id);
    if (!node) {
        return 0;
    }
    out_xform->position = {node->transform.position.x, node->transform.position.y, node->transform.position.z};
    out_xform->rotation_deg = {
        node->transform.rotation_deg.x,
        node->transform.rotation_deg.y,
        node->transform.rotation_deg.z,
    };
    out_xform->scale = {node->transform.scale.x, node->transform.scale.y, node->transform.scale.z};
    return 1;
}

int test_api_set_transform(void* ctx, IrigeNodeId node_id, const IrigeTransform* xform) {
    auto* tc = static_cast<TestScriptContext*>(ctx);
    if (!tc || !tc->scene || !xform) {
        return 0;
    }
    auto* node = tc->scene->find_node(node_id);
    if (!node) {
        return 0;
    }
    node->transform.position = {xform->position.x, xform->position.y, xform->position.z};
    node->transform.rotation_deg = {xform->rotation_deg.x, xform->rotation_deg.y, xform->rotation_deg.z};
    node->transform.scale = {xform->scale.x, xform->scale.y, xform->scale.z};
    if (tc->camera && node_id == tc->scene->camera_node_id()) {
        tc->scene->sync_to_camera(*tc->camera);
    } else if (node_id == tc->scene->sun_node_id()) {
        tc->scene->sync_to_sun_from_node();
    }
    return 1;
}

float test_api_get_sun(void* ctx) {
    const auto* tc = static_cast<const TestScriptContext*>(ctx);
    return (tc && tc->scene) ? tc->scene->sun().azimuth_rad : 0.0f;
}

void test_api_set_sun(void* ctx, float angle_rad) {
    auto* tc = static_cast<TestScriptContext*>(ctx);
    if (tc && tc->scene && std::isfinite(angle_rad)) {
        tc->scene->sun().azimuth_rad = angle_rad;
        tc->scene->sync_from_sun_to_node();
    }
}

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

    // ConsoleLog wrap-around past kCapacity keeps sequence() strictly monotonic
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

    // Core nodes cannot be removed, and second Root cannot be created
    IRIGE_CHECK(!scene.remove_node(scene.root_id()));
    IRIGE_CHECK(!scene.remove_node(scene.camera_node_id()));
    IRIGE_CHECK(!scene.remove_node(scene.sun_node_id()));
    IRIGE_CHECK(!scene.remove_node(scene.terrain_node_id()));
    IRIGE_CHECK(!scene.remove_node(scene.swarm_node_id()));
    IRIGE_CHECK(scene.add_node("SecondRoot", irige::scene::NodeType::Root) == irige::scene::kInvalidNodeId);
    IRIGE_CHECK(scene.node_count() == 8);

    // Dangling parent_id falls back cleanly to Root
    const auto orphan = scene.add_node("FallbackChild", irige::scene::NodeType::Empty, 999999ull);
    IRIGE_CHECK(orphan != irige::scene::kInvalidNodeId);
    IRIGE_CHECK(scene.find_node(orphan)->parent_id == scene.root_id());
    IRIGE_CHECK(scene.remove_node(orphan));

    // Subtree insertion & recursive deletion
    const auto parent = scene.add_node("PropGroup", irige::scene::NodeType::Empty, scene.root_id());
    const auto child = scene.add_node("PropChild", irige::scene::NodeType::Empty, parent);
    IRIGE_CHECK(parent != irige::scene::kInvalidNodeId);
    IRIGE_CHECK(child != irige::scene::kInvalidNodeId);
    IRIGE_CHECK(scene.node_count() == 10);

    IRIGE_CHECK(scene.remove_node(parent));
    IRIGE_CHECK(scene.node_count() == 8);
    IRIGE_CHECK(scene.find_node(parent) == nullptr);
    IRIGE_CHECK(scene.find_node(child) == nullptr);

    // Parent Root transform propagates through world_matrix() to Terrain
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

    // SunLight Transform rotation syncs cleanly to SunSettings
    auto* sun_node = scene.find_node(scene.sun_node_id());
    IRIGE_CHECK(sun_node != nullptr);
    sun_node->transform.rotation_deg = glm::vec3{-45.0f, 90.0f, 0.0f};
    scene.sync_to_sun_from_node();
    IRIGE_CHECK(std::abs(scene.sun().elevation_deg - 45.0f) < 1e-4f);
    IRIGE_CHECK(std::abs(scene.sun().azimuth_rad - glm::radians(90.0f)) < 1e-4f);
    scene.sun().elevation_deg = 24.0f;
    scene.sun().azimuth_rad = 0.55f;
    scene.sync_from_sun_to_node();

    // Snapshot capture and restore remain accurate across node additions/removals & active toggles
    const auto extra_a = scene.add_node("ExtraA", irige::scene::NodeType::Empty, scene.root_id());
    const auto extra_b = scene.add_node("ExtraB", irige::scene::NodeType::Empty, scene.root_id());
    scene.find_node(extra_b)->transform.position = glm::vec3{7.0f, 8.0f, 9.0f};
    const auto snap = scene.capture_snapshot(cam);
    IRIGE_CHECK(scene.remove_node(extra_a));  // Shifts array indices!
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

    // Degenerate terrain parameters clamp cleanly with zero NaN normals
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

int test_native_script_host_and_hot_reload(const std::filesystem::path& exe_dir) {
    irige::scene::Scene scene;
    irige::scene::Camera cam;
    scene.sync_to_camera(cam);
    irige::editor::ConsoleLog console;
    TestScriptContext ctx{&scene, &cam, &console};

    const IrigeEngineAPI api{
        &ctx,
        &test_api_log,
        &test_api_find_node,
        &test_api_get_transform,
        &test_api_set_transform,
        &test_api_get_sun,
        &test_api_set_sun,
        nullptr,
        nullptr,
        nullptr,
        nullptr,
        nullptr,
        nullptr,
        nullptr,
        nullptr,
    };

    irige::scripting::NativeScriptHost host;
    host.init(api, exe_dir);

    auto* sun = scene.find_node(scene.sun_node_id());
    auto* cam_node = scene.find_node(scene.camera_node_id());
    IRIGE_CHECK(sun != nullptr && cam_node != nullptr);

    irige::scene::Scene::set_node_script(*sun, "scripts/rust_day_cycle");
    irige::scene::Scene::set_node_script(*cam_node, "scripts/cpp_camera_bob");

    IRIGE_CHECK(host.sync_node(sun->id, sun->script_path, true, false, sun->active));
    IRIGE_CHECK(host.sync_node(cam_node->id, cam_node->script_path, true, false, cam_node->active));

    IRIGE_CHECK(host.query_slot(sun->id).status == irige::scripting::ScriptStatus::Loaded);
    IRIGE_CHECK(host.query_slot(cam_node->id).status == irige::scripting::ScriptStatus::Loaded);
    IRIGE_CHECK(host.query_slot(sun->id).script_name == "rust_day_cycle");
    IRIGE_CHECK(host.query_slot(cam_node->id).script_name == "cpp_camera_bob");

    const float initial_sun = scene.sun().azimuth_rad;
    const float initial_cam_y = cam.position.y;

    host.start_all(scene);
    IRIGE_CHECK(host.query_slot(sun->id).status == irige::scripting::ScriptStatus::Running);
    IRIGE_CHECK(host.query_slot(cam_node->id).status == irige::scripting::ScriptStatus::Running);

    for (int i = 0; i < 30; ++i) {
        host.update_all(1.0f / 60.0f);
    }

    const float sun_after_play = scene.sun().azimuth_rad;
    const float cam_y_after_play = cam.position.y;
    IRIGE_CHECK(std::abs(sun_after_play - initial_sun) > 0.05f);
    IRIGE_CHECK(std::abs(cam_y_after_play - initial_cam_y) > 0.05f);

    // Disabling node->active blocks on_update AND persists across reload_all
    sun->active = false;
    host.set_node_active(sun->id, false, true, false);
    host.update_all(0.5f);
    IRIGE_CHECK(std::abs(scene.sun().azimuth_rad - sun_after_play) < 1e-6f);
    host.reload_all(scene, true, false);
    IRIGE_CHECK(host.query_slot(sun->id).status == irige::scripting::ScriptStatus::Loaded);
    host.update_all(0.5f);
    IRIGE_CHECK(std::abs(scene.sun().azimuth_rad - sun_after_play) < 1e-6f);

    // Re-enabling node->active initializes and resumes ticks
    sun->active = true;
    host.set_node_active(sun->id, true, true, false);
    IRIGE_CHECK(host.query_slot(sun->id).status == irige::scripting::ScriptStatus::Running);
    host.update_all(0.1f);
    IRIGE_CHECK(std::abs(scene.sun().azimuth_rad - sun_after_play) > 0.01f);

    // Pause blocks on_update ticks
    const float sun_before_pause = scene.sun().azimuth_rad;
    const float cam_before_pause = cam.position.y;
    host.pause_all();
    IRIGE_CHECK(host.query_slot(sun->id).status == irige::scripting::ScriptStatus::Paused);
    host.update_all(0.5f);
    IRIGE_CHECK(std::abs(scene.sun().azimuth_rad - sun_before_pause) < 1e-6f);
    IRIGE_CHECK(std::abs(cam.position.y - cam_before_pause) < 1e-6f);

    // Resume continues ticking
    host.resume_all();
    host.update_all(0.1f);
    IRIGE_CHECK(std::abs(scene.sun().azimuth_rad - sun_before_pause) > 0.01f);

    // Sibling host shutdown must not remove this host's shadow directory
    {
        irige::scripting::NativeScriptHost sibling;
        sibling.init(api, exe_dir);
        IRIGE_CHECK(sibling.sync_node(sun->id, sun->script_path, true, false, true));
        sibling.shutdown();
    }
    host.reload_all(scene, true, false);
    IRIGE_CHECK(host.query_slot(sun->id).status == irige::scripting::ScriptStatus::Running);

    // Live shadow-copy hot-reload while overwriting source file on disk
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path hot_dir = fs::temp_directory_path(ec) / "irige_hot_reload_test";
    fs::create_directories(hot_dir, ec);
#if defined(_WIN32)
    const fs::path src_lib = exe_dir / "scripts" / "cpp_camera_bob.dll";
    const fs::path hot_lib = hot_dir / "live_bob_test.dll";
#elif defined(__APPLE__)
    const fs::path src_lib = exe_dir / "scripts" / "libcpp_camera_bob.dylib";
    const fs::path hot_lib = hot_dir / "liblive_bob_test.dylib";
#else
    const fs::path src_lib = exe_dir / "scripts" / "libcpp_camera_bob.so";
    const fs::path hot_lib = hot_dir / "liblive_bob_test.so";
#endif
    IRIGE_CHECK(fs::copy_file(src_lib, hot_lib, fs::copy_options::overwrite_existing, ec));

    const auto temp_node = scene.add_node("HotNode", irige::scene::NodeType::Empty, scene.root_id());
    auto* hot_node = scene.find_node(temp_node);
    IRIGE_CHECK(hot_node != nullptr);
    irige::scene::Scene::set_node_script(*hot_node, hot_lib.string());
    IRIGE_CHECK(host.sync_node(temp_node, hot_node->script_path, true, true, true));
    const auto gen_before = host.query_slot(temp_node).generation;

    // Overwrite source file while loaded & running (verifies shadow copy avoids locks/SIGBUS)
    IRIGE_CHECK(fs::copy_file(src_lib, hot_lib, fs::copy_options::overwrite_existing, ec));
    host.reload_all(scene, true, false);
    const auto gen_after = host.query_slot(temp_node).generation;
    IRIGE_CHECK(gen_after > gen_before);
    IRIGE_CHECK(host.query_slot(temp_node).status == irige::scripting::ScriptStatus::Running);

    // Node removal pruning
    IRIGE_CHECK(scene.remove_node(temp_node));
    host.prune_missing_nodes(scene);
    IRIGE_CHECK(host.query_slot(temp_node).status == irige::scripting::ScriptStatus::Unloaded);

    // Error edge cases: missing file, empty file, ABI mismatch fixture, missing entry fixture, empty path
    const auto err_node = scene.add_node("ErrNode", irige::scene::NodeType::Empty, scene.root_id());
    IRIGE_CHECK(!host.sync_node(err_node, "/nonexistent/irige/missing_script.so", true, false));
    IRIGE_CHECK(host.query_slot(err_node).status == irige::scripting::ScriptStatus::Error);

    const fs::path empty_file = hot_dir / "empty_bad.so";
    {
        std::ofstream ofs(empty_file, std::ios::binary);
    }
    IRIGE_CHECK(!host.sync_node(err_node, empty_file.string(), true, false));
    IRIGE_CHECK(host.query_slot(err_node).status == irige::scripting::ScriptStatus::Error);

    IRIGE_CHECK(host.can_resolve("fixtures/irige_bad_abi_fixture"));
    IRIGE_CHECK(!host.sync_node(err_node, "fixtures/irige_bad_abi_fixture", true, false));
    IRIGE_CHECK(host.query_slot(err_node).status == irige::scripting::ScriptStatus::Error);
    IRIGE_CHECK(host.query_slot(err_node).detail.find("ABI mismatch") != std::string_view::npos);

    IRIGE_CHECK(host.can_resolve("fixtures/irige_missing_entry_fixture"));
    IRIGE_CHECK(!host.sync_node(err_node, "fixtures/irige_missing_entry_fixture", true, false));
    IRIGE_CHECK(host.query_slot(err_node).status == irige::scripting::ScriptStatus::Error);

    IRIGE_CHECK(host.sync_node(err_node, "", true, false));
    IRIGE_CHECK(host.query_slot(err_node).status == irige::scripting::ScriptStatus::Unloaded);

    host.stop_all();
    host.shutdown();
    fs::remove_all(hot_dir, ec);

    std::cout << "[PASS] test_native_script_host_and_hot_reload\n";
    return 0;
}

int test_ecs_10k_cull_and_pack() {
    IrigeEcsWorld* world = irige_ecs_create(IRIGE_ECS_MAX_ENTITIES);
    IRIGE_CHECK(world != nullptr);
    IRIGE_CHECK(irige_ecs_capacity(world) == IRIGE_ECS_MAX_ENTITIES);

    const std::uint32_t spawned = irige_ecs_spawn_grid(world, 10000u, 360.0f, 48.0f, 1337u, 4u, 2026u);
    IRIGE_CHECK(spawned == 10000u);
    IRIGE_CHECK(irige_ecs_count(world) == 10000u);

    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 10; ++i) {
        irige_ecs_step(world, 1.0f / 60.0f, 160.0f, 1.0f, 360.0f, 48.0f, 1337u);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double avg_step_ms =
        std::chrono::duration<double, std::milli>(t1 - t0).count() / 10.0;

    std::vector<IrigeInstanceData> staging(10000u);
    std::array<IrigeDrawBucket, IRIGE_ECS_MESH_COUNT> buckets{};

    // With culling disabled, all 10,000 instances pack contiguously across the 3 mesh buckets
    const std::uint32_t unculled = irige_ecs_cull_and_pack(
        world,
        nullptr,
        0u,
        staging.data(),
        static_cast<std::uint32_t>(staging.size()),
        buckets.data(),
        static_cast<std::uint32_t>(buckets.size()));
    IRIGE_CHECK(unculled == 10000u);
    IRIGE_CHECK(buckets[0].base_instance == 0u);
    IRIGE_CHECK(buckets[1].base_instance == buckets[0].instance_count);
    IRIGE_CHECK(buckets[2].base_instance == buckets[0].instance_count + buckets[1].instance_count);
    IRIGE_CHECK(buckets[0].instance_count + buckets[1].instance_count + buckets[2].instance_count == 10000u);
    IRIGE_CHECK(buckets[0].instance_count > 2000u);
    IRIGE_CHECK(buckets[1].instance_count > 2000u);
    IRIGE_CHECK(buckets[2].instance_count > 2000u);

    // Extract frustum planes from default camera looking at terrain
    irige::scene::Camera cam;
    const glm::mat4 vp = cam.projection_matrix(16.0f / 9.0f) * cam.view_matrix();
    const glm::vec4 row0{vp[0][0], vp[1][0], vp[2][0], vp[3][0]};
    const glm::vec4 row1{vp[0][1], vp[1][1], vp[2][1], vp[3][1]};
    const glm::vec4 row2{vp[0][2], vp[1][2], vp[2][2], vp[3][2]};
    const glm::vec4 row3{vp[0][3], vp[1][3], vp[2][3], vp[3][3]};
    const glm::vec4 raw[6] = {
        row3 + row0, row3 - row0, row3 + row1, row3 - row1, row3 + row2, row3 - row2,
    };
    float planes[24]{};
    for (int i = 0; i < 6; ++i) {
        const glm::vec4 norm = raw[i] / glm::length(glm::vec3(raw[i]));
        planes[i * 4 + 0] = norm.x;
        planes[i * 4 + 1] = norm.y;
        planes[i * 4 + 2] = norm.z;
        planes[i * 4 + 3] = norm.w;
    }

    const std::uint32_t culled = irige_ecs_cull_and_pack(
        world,
        planes,
        1u,
        staging.data(),
        static_cast<std::uint32_t>(staging.size()),
        buckets.data(),
        static_cast<std::uint32_t>(buckets.size()));
    IRIGE_CHECK(culled > 0u && culled < 10000u);
    IRIGE_CHECK(buckets[0].instance_count + buckets[1].instance_count + buckets[2].instance_count == culled);

    // Looking high above terrain (+Y) should cull all grounded entities
    cam.position = glm::vec3{0.0f, 500.0f, 0.0f};
    cam.pitch_deg = 85.0f;
    const glm::mat4 sky_vp = cam.projection_matrix(1.0f) * cam.view_matrix();
    const glm::vec4 srow0{sky_vp[0][0], sky_vp[1][0], sky_vp[2][0], sky_vp[3][0]};
    const glm::vec4 srow1{sky_vp[0][1], sky_vp[1][1], sky_vp[2][1], sky_vp[3][1]};
    const glm::vec4 srow2{sky_vp[0][2], sky_vp[1][2], sky_vp[2][2], sky_vp[3][2]};
    const glm::vec4 srow3{sky_vp[0][3], sky_vp[1][3], sky_vp[2][3], sky_vp[3][3]};
    const glm::vec4 sraw[6] = {
        srow3 + srow0, srow3 - srow0, srow3 + srow1, srow3 - srow1, srow3 + srow2, srow3 - srow2,
    };
    for (int i = 0; i < 6; ++i) {
        const glm::vec4 norm = sraw[i] / glm::length(glm::vec3(sraw[i]));
        planes[i * 4 + 0] = norm.x;
        planes[i * 4 + 1] = norm.y;
        planes[i * 4 + 2] = norm.z;
        planes[i * 4 + 3] = norm.w;
    }
    const std::uint32_t sky_vis = irige_ecs_cull_and_pack(
        world,
        planes,
        1u,
        staging.data(),
        static_cast<std::uint32_t>(staging.size()),
        buckets.data(),
        static_cast<std::uint32_t>(buckets.size()));
    IRIGE_CHECK(sky_vis == 0u);

    irige_ecs_destroy(world);
    std::cout << "[PASS] test_ecs_10k_cull_and_pack (10K step avg: " << avg_step_ms << " ms)\n";
    return 0;
}

int test_rhi_fbo_and_editor(const std::filesystem::path& exe_dir, const std::filesystem::path& project_root) {
    if (!glfwInit()) {
        std::cout << "[SKIP] test_rhi_fbo_and_editor (no display server available)\n";
        return 0;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);

    GLFWwindow* window = glfwCreateWindow(960, 640, "Irige Test Window", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        std::cout << "[SKIP] test_rhi_fbo_and_editor (OpenGL 4.5 context unavailable)\n";
        return 0;
    }
    glfwMakeContextCurrent(window);

    auto renderer = irige::rhi::create_renderer(irige::rhi::BackendAPI::OpenGL45);
    IRIGE_CHECK(renderer != nullptr);

    const auto shader_vert = (project_root / "shaders" / "pbr_terrain.vert").string();
    const auto shader_frag = (project_root / "shaders" / "pbr_terrain.frag").string();
    irige::rhi::RendererInitDesc desc{
        irige::rhi::BackendAPI::OpenGL45,
        glfwGetProcAddress,
        shader_vert,
        shader_frag,
    };
    IRIGE_CHECK(renderer->init(desc));

    const auto cfg = irige::world::make_highland_config(irige::rhi::QualityPreset::Low, 1337u);
    const auto mesh = irige::world::generate_highland_terrain(cfg);
    renderer->upload_terrain(mesh.as_view());
    IRIGE_CHECK(renderer->triangle_count() == (cfg.grid_size - 1) * (cfg.grid_size - 1) * 2u);

    // Clear any pre-existing GL errors before FBO assertions
    while (irige::rhi::gl::GetError() != GL_NO_ERROR) {}

    irige::rhi::Framebuffer fbo;
    IRIGE_CHECK(fbo.create(320, 180));
    IRIGE_CHECK(fbo.is_valid());
    IRIGE_CHECK(fbo.width() == 320 && fbo.height() == 180);
    IRIGE_CHECK(fbo.vram_bytes() == static_cast<std::size_t>(320) * 180u * 8u);
    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

    // Edge case: 0 / negative resize clamps cleanly to 1x1
    IRIGE_CHECK(fbo.resize(0, -10));
    IRIGE_CHECK(fbo.is_valid());
    IRIGE_CHECK(fbo.width() == 1 && fbo.height() == 1);
    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

    // Resize to test resolution and draw PBR terrain into offscreen FBO
    IRIGE_CHECK(fbo.resize(256, 256));
    IRIGE_CHECK(fbo.width() == 256 && fbo.height() == 256);

    irige::scene::Camera cam;
    irige::rhi::FrameUniforms frame{};
    frame.view_proj = cam.projection_matrix(1.0f) * cam.view_matrix();
    frame.camera_pos = cam.position;

    fbo.bind();
    renderer->resize(256, 256);
    renderer->begin_frame();
    renderer->draw_terrain(frame);

    // Read pixels from bottom/center (terrain) and top (sky) inside FBO to verify actual render output
    std::vector<unsigned char> pixels(256u * 256u * 4u, 0);
    irige::rhi::gl::ReadPixels(0, 0, 256, 256, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    fbo.unbind();
    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

    const auto pixel_at = [&](int x, int y) {
        const std::size_t idx = (static_cast<std::size_t>(y) * 256u + static_cast<std::size_t>(x)) * 4u;
        return glm::ivec3{pixels[idx], pixels[idx + 1], pixels[idx + 2]};
    };
    const glm::ivec3 sky_px = pixel_at(128, 245);
    const glm::ivec3 terrain_px = pixel_at(128, 30);
    IRIGE_CHECK(sky_px != glm::ivec3(0));
    IRIGE_CHECK(terrain_px != glm::ivec3(0));
    IRIGE_CHECK(sky_px != terrain_px);

    // Verify MeshLibrary + InstancedPass (glMultiDrawElementsIndirect) renders entities cleanly into FBO
    irige::rhi::MeshLibrary mesh_lib;
    IRIGE_CHECK(mesh_lib.create());
    IRIGE_CHECK(mesh_lib.is_valid());
    IRIGE_CHECK(mesh_lib.total_triangles() > 50u);

    irige::rhi::InstancedPass inst_pass;
    IRIGE_CHECK(inst_pass.init(
        (project_root / "shaders" / "pbr_instanced.vert").string(),
        (project_root / "shaders" / "pbr_instanced.frag").string()));
    IRIGE_CHECK(inst_pass.is_valid());

    // Place 3 entities directly in front of a close camera on empty sky background
    std::array<IrigeInstanceData, 3> direct_instances{};
    for (std::size_t i = 0; i < 3; ++i) {
        const float x_off = (static_cast<float>(i) - 1.0f) * 2.2f;
        direct_instances[i] = IrigeInstanceData{
            {
                1.2f, 0.0f, 0.0f, 0.0f,
                0.0f, 1.2f, 0.0f, 0.0f,
                0.0f, 0.0f, 1.2f, 0.0f,
                x_off, 0.0f, 0.0f, 1.0f,
            },
            {0.92f, 0.25f, 0.15f, 0.35f},
        };
    }
    const std::array<IrigeDrawBucket, 3> direct_buckets{{
        {0u, 1u},
        {1u, 1u},
        {2u, 1u},
    }};
    std::array<irige::rhi::DrawElementsIndirectCommand, 3> direct_cmds{};

    irige::scene::Camera inst_cam;
    inst_cam.position = glm::vec3{0.0f, 1.2f, 6.0f};
    inst_cam.yaw_deg = -90.0f;
    inst_cam.pitch_deg = 0.0f;
    irige::rhi::FrameUniforms inst_frame{};
    inst_frame.view_proj = inst_cam.projection_matrix(1.0f) * inst_cam.view_matrix();
    inst_frame.camera_pos = inst_cam.position;

    fbo.bind();
    renderer->resize(256, 256);
    renderer->begin_frame();
    const std::uint32_t inst_draws = inst_pass.render(
        inst_frame,
        mesh_lib,
        direct_instances,
        direct_buckets,
        direct_cmds);
    IRIGE_CHECK(inst_draws == 1u);
    irige::rhi::gl::ReadPixels(0, 0, 256, 256, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    fbo.unbind();
    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

    const glm::ivec3 inst_sky_px = pixel_at(128, 250);
    const glm::ivec3 inst_center_px = pixel_at(128, 128);
    IRIGE_CHECK(inst_center_px != inst_sky_px);

    // Stage 7: Triple-buffered Ring SSBO + Ring Indirect Command Buffer non-overlapping multi-batch checks
    {
        inst_pass.begin_frame();
        const std::size_t frame_a = inst_pass.ring_frame();
        const std::size_t align = inst_pass.ssbo_offset_alignment();
        IRIGE_CHECK(align >= 256u);

        const std::size_t cmds0 = inst_pass.upload_batch(mesh_lib, direct_instances, direct_buckets, direct_cmds);
        const std::size_t off0 = inst_pass.current_ssbo_offset();
        const std::size_t ind0 = inst_pass.current_indirect_offset();
        IRIGE_CHECK(cmds0 == 3u);
        IRIGE_CHECK(off0 % align == 0u);

        // Simulate 4 back-to-back batches inside one frame (Shadow Swarm -> Shadow Player -> Color Swarm -> Color Player)
        const std::size_t cmds1 = inst_pass.upload_batch(mesh_lib, direct_instances, direct_buckets, direct_cmds);
        const std::size_t off1 = inst_pass.current_ssbo_offset();
        const std::size_t ind1 = inst_pass.current_indirect_offset();
        IRIGE_CHECK(cmds1 == 3u && off1 > off0 && (off1 % align == 0u) && ind1 > ind0);

        const std::size_t cmds2 = inst_pass.upload_batch(mesh_lib, direct_instances, direct_buckets, direct_cmds);
        const std::size_t off2 = inst_pass.current_ssbo_offset();
        const std::size_t ind2 = inst_pass.current_indirect_offset();
        IRIGE_CHECK(cmds2 == 3u && off2 > off1 && (off2 % align == 0u) && ind2 > ind1);

        const std::size_t cmds3 = inst_pass.upload_batch(mesh_lib, direct_instances, direct_buckets, direct_cmds);
        const std::size_t off3 = inst_pass.current_ssbo_offset();
        const std::size_t ind3 = inst_pass.current_indirect_offset();
        IRIGE_CHECK(cmds3 == 3u && off3 > off2 && (off3 % align == 0u) && ind3 > ind2);

        fbo.bind();
        renderer->resize(256, 256);
        renderer->begin_frame();
        const std::uint32_t ring_draw = inst_pass.render(inst_frame, mesh_lib, direct_instances, direct_buckets, direct_cmds);
        IRIGE_CHECK(ring_draw == 1u);
        IRIGE_CHECK(inst_pass.current_ssbo_offset() > off3);
        fbo.unbind();
        IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

        // Advance 3 frames to verify full ring cycle wraps cleanly back to frame_a
        inst_pass.begin_frame();
        const std::size_t frame_b = inst_pass.ring_frame();
        IRIGE_CHECK(frame_b != frame_a);
        inst_pass.begin_frame();
        const std::size_t frame_c = inst_pass.ring_frame();
        IRIGE_CHECK(frame_c != frame_a && frame_c != frame_b);
        inst_pass.begin_frame();
        IRIGE_CHECK(inst_pass.ring_frame() == frame_a);
    }

    // Stage 4: glTF / .glb PBR importer (valid asset + missing/corrupt error handling)
    irige::assets::GpuMeshModel sample_model;
    std::string import_err;
    IRIGE_CHECK(irige::assets::GltfImporter::load(
        project_root / "assets" / "models" / "sample_pillar.glb", sample_model, import_err));
    IRIGE_CHECK(sample_model.is_valid());
    IRIGE_CHECK(sample_model.primitives.size() == 1u);
    IRIGE_CHECK(sample_model.total_triangles == 32u);
    IRIGE_CHECK(sample_model.textures.size() == 3u);
    IRIGE_CHECK(sample_model.aabb_max.y > 3.0f);

    irige::assets::GpuMeshModel bad_model;
    IRIGE_CHECK(!irige::assets::GltfImporter::load(
        project_root / "assets" / "models" / "missing_nonexistent.glb", bad_model, import_err));
    IRIGE_CHECK(!import_err.empty());

    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path corrupt_glb = fs::temp_directory_path(ec) / "irige_corrupt_test.glb";
    {
        std::ofstream ofs(corrupt_glb, std::ios::binary);
        ofs << "not_a_valid_glb_header_0000";
    }
    IRIGE_CHECK(!irige::assets::GltfImporter::load(corrupt_glb, bad_model, import_err));
    fs::remove(corrupt_glb, ec);

    // Stage 4: ShadowPass + MeshPass real-time PCF directional shadow verification
    irige::rhi::ShadowPass shadow_pass;
    const irige::rhi::ShadowShaderPaths shadow_paths{
        (project_root / "shaders" / "shadow_terrain.vert").string(),
        (project_root / "shaders" / "shadow_terrain.frag").string(),
        (project_root / "shaders" / "shadow_instanced.vert").string(),
        (project_root / "shaders" / "shadow_instanced.frag").string(),
        (project_root / "shaders" / "shadow_mesh.vert").string(),
        (project_root / "shaders" / "shadow_mesh.frag").string(),
    };
    IRIGE_CHECK(shadow_pass.init(shadow_paths, 2048));
    IRIGE_CHECK(shadow_pass.is_valid());
    IRIGE_CHECK(shadow_pass.resolution() == 2048);
    IRIGE_CHECK(shadow_pass.resize(1024) && shadow_pass.resolution() == 1024);
    IRIGE_CHECK(shadow_pass.resize(4096) && shadow_pass.resolution() == 4096);
    IRIGE_CHECK(shadow_pass.resize(2048) && shadow_pass.resolution() == 2048);

    irige::rhi::MeshPass mesh_pass;
    IRIGE_CHECK(mesh_pass.init(
        (project_root / "shaders" / "pbr_mesh.vert").string(),
        (project_root / "shaders" / "pbr_mesh.frag").string()));
    IRIGE_CHECK(mesh_pass.is_valid());

    // Upload a flat ground receiver (y = 0) and place sample_pillar.glb at origin casting shadow toward -Z
    const std::array<irige::rhi::MeshVertex, 4> flat_verts{{
        {{-24.0f, 0.0f,  24.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
        {{ 24.0f, 0.0f,  24.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
        {{ 24.0f, 0.0f, -24.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
        {{-24.0f, 0.0f, -24.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
    }};
    const std::array<std::uint32_t, 6> flat_indices{{0u, 1u, 2u, 0u, 2u, 3u}};
    renderer->upload_terrain(irige::rhi::MeshDataView{flat_verts, flat_indices});

    const glm::mat4 pillar_model = glm::scale(glm::mat4{1.0f}, glm::vec3{3.0f, 4.0f, 3.0f});
    const glm::vec3 test_sun_dir = glm::normalize(glm::vec3{0.0f, 1.0f, 1.0f});
    const glm::mat4 test_lvp = shadow_pass.compute_light_view_proj(test_sun_dir, glm::vec3{0.0f}, 24.0f);

    shadow_pass.begin(test_lvp);
    shadow_pass.draw_terrain(*renderer, glm::mat4{1.0f});
    IRIGE_CHECK(shadow_pass.draw_model(sample_model, pillar_model) == 1u);
    shadow_pass.end();

    irige::scene::Camera shadow_cam;
    shadow_cam.position = glm::vec3{0.0f, 10.0f, -5.0f};
    shadow_cam.yaw_deg = -90.0f;
    shadow_cam.pitch_deg = -85.0f;  // Look straight down at ground behind pillar (-Z)

    irige::rhi::FrameUniforms sframe{};
    sframe.view_proj = shadow_cam.projection_matrix(1.0f) * shadow_cam.view_matrix();
    sframe.model = glm::mat4{1.0f};
    sframe.light_view_proj = test_lvp;
    sframe.camera_pos = shadow_cam.position;
    sframe.sun_dir = test_sun_dir;
    sframe.sun_color = glm::vec3{3.2f, 2.5f, 1.8f};
    sframe.fog_density = 0.0f;
    sframe.shadow_map_texture = shadow_pass.depth_texture();
    sframe.shadow_bias = 0.0015f;

    auto render_shadow_probe = [&](float shadow_on) -> glm::ivec3 {
        sframe.shadow_enabled = shadow_on;
        fbo.bind();
        renderer->resize(256, 256);
        renderer->begin_frame();
        renderer->draw_terrain(sframe);
        mesh_pass.draw_model(sframe, sample_model, pillar_model, glm::vec3{1.0f}, 1.0f, 1.0f);
        irige::rhi::gl::ReadPixels(128, 128, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        fbo.unbind();
        return glm::ivec3{pixels[0], pixels[1], pixels[2]};
    };

    const glm::ivec3 shadowed_ground = render_shadow_probe(1.0f);
    const glm::ivec3 unshadowed_ground = render_shadow_probe(0.0f);
    IRIGE_CHECK(unshadowed_ground.r > shadowed_ground.r + 15);
    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

    sample_model.destroy();
    mesh_pass.shutdown();
    shadow_pass.shutdown();

    // Stage 9: GPU Skeletal Skinning + Animated Shadow Map verification
    {
        irige::assets::GpuMeshModel char_model;
        std::string char_err;
        IRIGE_CHECK(irige::assets::GltfImporter::load(
            project_root / "assets" / "models" / "sample_character.glb", char_model, char_err));
        IRIGE_CHECK(char_model.is_valid());
        IRIGE_CHECK(char_model.is_skinned());
        IRIGE_CHECK(char_model.primitives.size() == 1u);
        IRIGE_CHECK(char_model.primitives[0].skinned);
        IRIGE_CHECK(char_model.skeleton.bone_count() == 8u);
        IRIGE_CHECK(char_model.skeleton.clips.size() == 2u);

        irige::rhi::BonePaletteBuffer bone_buf;
        IRIGE_CHECK(bone_buf.init());

        irige::rhi::ShadowPass sk_shadow;
        irige::rhi::ShadowShaderPaths sk_shadow_paths = shadow_paths;
        sk_shadow_paths.skinned_mesh_vert = (project_root / "shaders" / "shadow_skinned.vert").string();
        IRIGE_CHECK(sk_shadow.init(sk_shadow_paths, 1024));

        irige::rhi::MeshPass sk_mesh;
        IRIGE_CHECK(sk_mesh.init(
            (project_root / "shaders" / "pbr_mesh.vert").string(),
            (project_root / "shaders" / "pbr_skinned.vert").string(),
            (project_root / "shaders" / "pbr_mesh.frag").string()));
        IRIGE_CHECK(sk_mesh.has_skinning());

        irige::animation::AnimationPlayer anim_eval;
        anim_eval.reset_to_bind(&char_model.skeleton);

        const glm::mat4 char_world{1.0f};
        const glm::vec3 sk_sun_dir = glm::normalize(glm::vec3{0.0f, 1.0f, 1.0f});
        const glm::mat4 sk_lvp = sk_shadow.compute_light_view_proj(sk_sun_dir, glm::vec3{0.0f}, 12.0f);

        auto render_skinned_probe = [&](int clip_idx, float time_sec, bool shadow_view) -> std::uint64_t {
            bone_buf.begin_frame();
            anim_eval.play_clip(clip_idx, true);
            anim_eval.set_time(&char_model.skeleton, time_sec);

            sk_shadow.begin(sk_lvp);
            sk_shadow.draw_terrain(*renderer, glm::mat4{1.0f});
            sk_shadow.draw_model(char_model, char_world, &bone_buf, anim_eval.skin_matrices());
            sk_shadow.end();

            irige::scene::Camera probe_cam;
            if (shadow_view) {
                probe_cam.position = glm::vec3{0.0f, 6.0f, -1.6f};
                probe_cam.yaw_deg = -90.0f;
                probe_cam.pitch_deg = -85.0f;
            } else {
                probe_cam.position = glm::vec3{0.0f, 1.1f, 3.6f};
                probe_cam.yaw_deg = -90.0f;
                probe_cam.pitch_deg = -4.0f;
            }

            irige::rhi::FrameUniforms pf{};
            pf.view_proj = probe_cam.projection_matrix(1.0f) * probe_cam.view_matrix();
            pf.model = glm::mat4{1.0f};
            pf.light_view_proj = sk_lvp;
            pf.camera_pos = probe_cam.position;
            pf.sun_dir = sk_sun_dir;
            pf.sun_color = glm::vec3{3.2f, 2.5f, 1.8f};
            pf.fog_density = 0.0f;
            pf.shadow_map_texture = sk_shadow.depth_texture();
            pf.shadow_enabled = 1.0f;
            pf.shadow_bias = 0.0015f;

            fbo.bind();
            renderer->resize(256, 256);
            renderer->begin_frame();
            renderer->draw_terrain(pf);
            sk_mesh.draw_model(
                pf,
                char_model,
                char_world,
                glm::vec3{1.0f},
                1.0f,
                1.0f,
                &bone_buf,
                anim_eval.skin_matrices());
            std::vector<std::uint8_t> rgba(256u * 256u * 4u, 0u);
            irige::rhi::gl::ReadPixels(0, 0, 256, 256, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
            fbo.unbind();

            std::uint64_t hash = 14695981039346656037ull;
            for (std::size_t i = 0; i < rgba.size(); i += 4u) {
                hash ^= rgba[i];
                hash *= 1099511628211ull;
                hash ^= rgba[i + 1u];
                hash *= 1099511628211ull;
                hash ^= rgba[i + 2u];
                hash *= 1099511628211ull;
            }
            return hash;
        };

        const std::uint64_t idle_color = render_skinned_probe(0, 0.0f, false);
        const std::uint64_t run_color = render_skinned_probe(1, 0.20f, false);
        IRIGE_CHECK(idle_color != run_color);

        const std::uint64_t idle_shadow = render_skinned_probe(0, 0.0f, true);
        const std::uint64_t run_shadow = render_skinned_probe(1, 0.20f, true);
        IRIGE_CHECK(idle_shadow != run_shadow);
        IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

        char_model.destroy();
        sk_mesh.shutdown();
        sk_shadow.shutdown();
        bone_buf.shutdown();
    }

    // Stage 11: GPU Texture Compression (BC7/DXT5) + Driver VRAM + Live Mipmap Bias
    {
        const auto caps = irige::rhi::probe_texture_compression_caps();
        std::vector<std::uint8_t> rgba_64(64u * 64u * 4u, 0u);
        for (std::size_t y = 0u; y < 64u; ++y) {
            for (std::size_t x = 0u; x < 64u; ++x) {
                const std::size_t idx = (y * 64u + x) * 4u;
                rgba_64[idx + 0u] = static_cast<std::uint8_t>((x * 4u) & 0xFFu);
                rgba_64[idx + 1u] = static_cast<std::uint8_t>((y * 4u) & 0xFFu);
                rgba_64[idx + 2u] = static_cast<std::uint8_t>(((x ^ y) * 4u) & 0xFFu);
                rgba_64[idx + 3u] = 255u;
            }
        }

        irige::rhi::TextureBudgetConfig uncomp_cfg{};
        uncomp_cfg.enable_compression = false;
        uncomp_cfg.quality = irige::rhi::TextureQuality::Ultra;

        irige::rhi::Texture2D tex_uncomp;
        IRIGE_CHECK(tex_uncomp.create_rgba8(
            64, 64, rgba_64.data(), true, true,
            GL_REPEAT, GL_REPEAT, GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR,
            &uncomp_cfg, &caps));
        IRIGE_CHECK(!tex_uncomp.is_compressed());
        IRIGE_CHECK(tex_uncomp.mip_levels() == 7);
        IRIGE_CHECK(tex_uncomp.base_level() == 0);
        IRIGE_CHECK(tex_uncomp.vram_bytes() == 21844u);

        irige::rhi::TextureBudgetConfig comp_cfg{};
        comp_cfg.enable_compression = true;
        comp_cfg.quality = irige::rhi::TextureQuality::Low;

        irige::rhi::Texture2D tex_comp;
        IRIGE_CHECK(tex_comp.create_rgba8(
            64, 64, rgba_64.data(), true, true,
            GL_REPEAT, GL_REPEAT, GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR,
            &comp_cfg, &caps));
        IRIGE_CHECK(tex_comp.mip_levels() == 7);
        IRIGE_CHECK(tex_comp.base_level() == 2);

        if (caps.preferred != irige::rhi::TextureCompressionFormat::Uncompressed) {
            IRIGE_CHECK(tex_comp.is_compressed());
            IRIGE_CHECK(tex_comp.vram_bytes() > 0u);
            IRIGE_CHECK(tex_comp.vram_bytes() < tex_uncomp.vram_bytes());
        }

        GLint gl_base_lvl = -1;
        irige::rhi::gl::GetTextureLevelParameteriv(
            tex_comp.handle(), 0, GL_TEXTURE_COMPRESSED, &gl_base_lvl);
        if (caps.preferred != irige::rhi::TextureCompressionFormat::Uncompressed) {
            IRIGE_CHECK(gl_base_lvl == 1);
        }

        // Live mip bias toggle without reloading from disk
        tex_comp.apply_mip_bias(irige::rhi::mip_bias_for_quality(irige::rhi::TextureQuality::Ultra));
        IRIGE_CHECK(tex_comp.base_level() == 0);
        tex_comp.apply_mip_bias(irige::rhi::mip_bias_for_quality(irige::rhi::TextureQuality::Low));
        IRIGE_CHECK(tex_comp.base_level() == 2);
        IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

        // Two-phase CPU decode + GPU upload produces valid compressed models
        irige::assets::CpuMeshModel cpu_pillar;
        std::string cpu_err;
        IRIGE_CHECK(irige::assets::GltfImporter::load_cpu_model(
            project_root / "assets" / "models" / "sample_pillar.glb", cpu_pillar, cpu_err));
        irige::assets::GpuMeshModel gpu_comp_pillar;
        irige::assets::GpuMeshModel gpu_uncomp_pillar;
        IRIGE_CHECK(irige::assets::GltfImporter::upload_cpu_model(
            cpu_pillar, gpu_comp_pillar, cpu_err, comp_cfg, &caps));
        IRIGE_CHECK(irige::assets::GltfImporter::upload_cpu_model(
            cpu_pillar, gpu_uncomp_pillar, cpu_err, uncomp_cfg, &caps));
        if (caps.preferred != irige::rhi::TextureCompressionFormat::Uncompressed) {
            IRIGE_CHECK(gpu_comp_pillar.total_vram_bytes < gpu_uncomp_pillar.total_vram_bytes);
        }
        gpu_comp_pillar.destroy();
        gpu_uncomp_pillar.destroy();
        tex_comp.destroy();
        tex_uncomp.destroy();
    }

    // Stage 11: AssetStreamer async worker, deduplication, error handling & zero-alloc idle polling
    {
        const fs::path pillar_path = project_root / "assets" / "models" / "sample_pillar.glb";
        const fs::path char_path = project_root / "assets" / "models" / "sample_character.glb";
        const fs::path missing_path = project_root / "assets" / "models" / "missing_stream_test.glb";
        const fs::path corrupt_stream = fs::temp_directory_path(ec) / "irige_stream_corrupt.glb";
        {
            std::ofstream ofs(corrupt_stream, std::ios::binary);
            ofs << "invalid_glb_stream_bytes";
        }

        irige::assets::AssetStreamer streamer;
        IRIGE_CHECK(streamer.is_running());

        irige::rhi::TextureBudgetConfig stream_budget{};
        stream_budget.enable_compression = true;
        stream_budget.quality = irige::rhi::TextureQuality::Medium;

        // Duplicate requests for the same path deduplicate cleanly
        IRIGE_CHECK(streamer.request_model(pillar_path.string(), stream_budget));
        IRIGE_CHECK(streamer.request_model(pillar_path.string(), stream_budget));
        IRIGE_CHECK(streamer.request_model(pillar_path.string(), stream_budget));
        IRIGE_CHECK(streamer.total_requests_enqueued() == 1u);

        IRIGE_CHECK(streamer.request_model(char_path.string(), stream_budget));
        IRIGE_CHECK(streamer.request_model(missing_path.string(), stream_budget));
        IRIGE_CHECK(streamer.request_model(corrupt_stream.string(), stream_budget));
        IRIGE_CHECK(streamer.total_requests_enqueued() == 4u);

        // 0 uploads/frame limit performs 0 GPU uploads
        IRIGE_CHECK(streamer.pump_gpu_uploads(0u) == 0u);

        const std::size_t drained = streamer.flush_pending();
        IRIGE_CHECK(drained == 2u);
        IRIGE_CHECK(streamer.pending_count() == 0u);
        IRIGE_CHECK(streamer.uploaded_count() == 2u);
        IRIGE_CHECK(streamer.failed_count() == 2u);

        IRIGE_CHECK(streamer.query_status(pillar_path.string()) == irige::assets::StreamStatus::Uploaded);
        IRIGE_CHECK(streamer.query_status(char_path.string()) == irige::assets::StreamStatus::Uploaded);
        IRIGE_CHECK(streamer.query_status(missing_path.string()) == irige::assets::StreamStatus::Failed);
        IRIGE_CHECK(streamer.query_status(corrupt_stream.string()) == irige::assets::StreamStatus::Failed);
        IRIGE_CHECK(!streamer.query_error(missing_path.string()).empty());

        const auto* up_pillar = streamer.find_uploaded_model(pillar_path.string());
        const auto* up_char = streamer.find_uploaded_model(char_path.string());
        IRIGE_CHECK(up_pillar != nullptr && up_pillar->total_triangles == 32u);
        IRIGE_CHECK(up_char != nullptr && up_char->is_skinned() && up_char->total_triangles == 108u);

        // Requesting an already-uploaded/cached model deduplicates without re-enqueueing
        IRIGE_CHECK(streamer.request_model(pillar_path.string(), stream_budget));
        IRIGE_CHECK(streamer.total_requests_enqueued() == 4u);
        IRIGE_CHECK(streamer.pending_count() == 0u);

        // Polling empty completion queue allocates 0 C++ heap bytes
        g_cpp_new_allocs.store(0, std::memory_order_relaxed);
        g_track_allocs.store(true, std::memory_order_relaxed);
        for (int i = 0; i < 20; ++i) {
            IRIGE_CHECK(streamer.pump_gpu_uploads(1u) == 0u);
        }
        g_track_allocs.store(false, std::memory_order_relaxed);
        IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);

        streamer.shutdown();
        IRIGE_CHECK(!streamer.is_running());
        IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);
        fs::remove(corrupt_stream, ec);
    }

    inst_pass.shutdown();
    mesh_lib.destroy();
    fbo.destroy();

    // Full EditorApp integration test (persist_layout=false keeps /tmp/irige_editor_layout.ini untouched)
    ImGui::SetAllocatorFunctions(&test_imgui_alloc, &test_imgui_free, nullptr);

    const fs::path test_history_file = fs::temp_directory_path(ec) / "irige_stage5_test_recent.txt";
    fs::remove(test_history_file, ec);

    irige::core::LinearArena arena(8u * 1024u * 1024u);
    irige::core::FrameTimer timer(1.0 / 60.0);
    irige::editor::EditorApp editor;
    IRIGE_CHECK(editor.init(
        window,
        renderer.get(),
        irige::rhi::QualityPreset::Low,
        exe_dir,
        project_root,
        false,
        nullptr,
        test_history_file,
        true));
    IRIGE_CHECK(editor.scene().node_count() == 8);
    IRIGE_CHECK(editor.audio_engine().is_initialized());
    IRIGE_CHECK(editor.audio_engine().is_null_backend());
    IRIGE_CHECK(editor.audio_engine().loaded_source_count() >= 1u);
    IRIGE_CHECK(editor.console().count() >= 3);
    IRIGE_CHECK(irige_ecs_count(editor.ecs_world()) == 10000u);
    IRIGE_CHECK(editor.shadow_pass().is_valid());
    IRIGE_CHECK(editor.shadow_pass().resolution() == 2048);
    IRIGE_CHECK(editor.physics_world() != nullptr);
    IRIGE_CHECK(irige_physics_collider_count(editor.physics_world()) >= 1u);

    const auto* player_init = editor.scene().find_node(editor.scene().player_node_id());
    IRIGE_CHECK(player_init != nullptr);
    IRIGE_CHECK(player_init->type == irige::scene::NodeType::CharacterBody3D);
    const IrigeTerrainParams init_tp{
        editor.scene().terrain().world_size,
        editor.scene().terrain().max_height,
        editor.scene().terrain().seed,
        editor.scene().terrain().octaves,
    };
    const float player_ground_h = irige_terrain_sample_height(
        player_init->transform.position.x,
        player_init->transform.position.z,
        &init_tp);
    IRIGE_CHECK(std::abs(player_init->transform.position.y - player_ground_h) < 0.05f);

    const auto* pillar_node = editor.scene().find_node(editor.scene().sample_pillar_node_id());
    IRIGE_CHECK(pillar_node != nullptr);
    const auto* pillar_gpu = editor.cached_model(pillar_node->model_cache_idx);
    IRIGE_CHECK(pillar_gpu != nullptr && pillar_gpu->total_triangles == 32u);

    IRIGE_CHECK(std::string_view(player_init->asset_path) == "assets/models/sample_character.glb");
    const auto* player_gpu = editor.cached_model(player_init->model_cache_idx);
    IRIGE_CHECK(player_gpu != nullptr && player_gpu->is_skinned());
    IRIGE_CHECK(player_gpu->skeleton.bone_count() == 8u);
    IRIGE_CHECK(player_gpu->skeleton.clips.size() == 2u);

    // Warm up dockspace + ImGui buffers across initial frames
    for (int i = 0; i < 4; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(18));
        editor.tick_and_render(arena, timer);
    }
    IRIGE_CHECK(editor.viewport_framebuffer().is_valid());
    IRIGE_CHECK(editor.viewport_framebuffer().width() > 100);
    IRIGE_CHECK(editor.viewport_framebuffer().height() > 100);
    // 4 shadow draws (terrain + instanced + pillar + player) + 4 color draws = 8 draws total
    IRIGE_CHECK(editor.last_draw_calls() == 8u);
    IRIGE_CHECK(editor.last_total_entities() == 10000u);
    IRIGE_CHECK(editor.last_visible_entities() > 0u && editor.last_visible_entities() < 10000u);

    // Disabling frustum culling outputs all 10,000 entities in 1 indirect draw
    editor.scene().swarm().frustum_culling = false;
    editor.tick_and_render(arena, timer);
    IRIGE_CHECK(editor.last_visible_entities() == 10000u);
    IRIGE_CHECK(editor.last_draw_calls() == 8u);
    editor.scene().swarm().frustum_culling = true;
    editor.tick_and_render(arena, timer);

    // Verify zero per-frame C++ / ImGui heap allocations during steady-state 10,000-entity Stopped frames
    // across EntitySwarm, SunLight Shadow Settings, MeshInstance, and CharacterBody3D Inspectors
    for (const auto node_to_inspect : {
             editor.scene().swarm_node_id(),
             editor.scene().sun_node_id(),
             editor.scene().sample_pillar_node_id(),
             editor.scene().player_node_id()}) {
        editor.select_node(node_to_inspect);
        editor.tick_and_render(arena, timer);

        g_cpp_new_allocs.store(0, std::memory_order_relaxed);
        g_imgui_allocs.store(0, std::memory_order_relaxed);
        g_track_allocs.store(true, std::memory_order_relaxed);
        for (int i = 0; i < 6; ++i) {
            editor.tick_and_render(arena, timer);
        }
        g_track_allocs.store(false, std::memory_order_relaxed);
        const std::size_t stopped_cpp_allocs = g_cpp_new_allocs.load(std::memory_order_relaxed);
        const std::size_t stopped_imgui_allocs = g_imgui_allocs.load(std::memory_order_relaxed);
        IRIGE_CHECK(stopped_cpp_allocs == 0);
        IRIGE_CHECK(stopped_imgui_allocs == 0);
    }

    // Verify 0 entities and max capacity (16,384) edge cases cleanly
    editor.scene().swarm().entity_count = 0u;
    editor.respawn_swarm();
    editor.tick_and_render(arena, timer);
    IRIGE_CHECK(editor.last_total_entities() == 0u);
    IRIGE_CHECK(editor.last_visible_entities() == 0u);
    IRIGE_CHECK(editor.last_draw_calls() == 6u);  // terrain + pillar + player in shadow & color

    editor.scene().swarm().entity_count = IRIGE_ECS_MAX_ENTITIES;
    editor.scene().swarm().frustum_culling = false;
    editor.respawn_swarm();
    editor.tick_and_render(arena, timer);
    IRIGE_CHECK(editor.last_total_entities() == IRIGE_ECS_MAX_ENTITIES);
    IRIGE_CHECK(editor.last_visible_entities() == IRIGE_ECS_MAX_ENTITIES);
    IRIGE_CHECK(editor.last_draw_calls() == 8u);

    editor.scene().swarm().entity_count = 10000u;
    editor.scene().swarm().frustum_culling = true;
    editor.respawn_swarm();
    editor.tick_and_render(arena, timer);
    IRIGE_CHECK(editor.last_total_entities() == 10000u);

    // Disabling EntitySwarm Active drops indirect draw calls while keeping terrain + pillar + player intact
    editor.scene().find_node(editor.scene().swarm_node_id())->active = false;
    editor.tick_and_render(arena, timer);
    IRIGE_CHECK(editor.last_draw_calls() == 6u);
    IRIGE_CHECK(editor.last_visible_entities() == 0u);
    editor.scene().find_node(editor.scene().swarm_node_id())->active = true;
    editor.tick_and_render(arena, timer);
    IRIGE_CHECK(editor.last_draw_calls() == 8u);

    // Verify input isolation: when WantTextInput is active, camera stays locked
    const glm::vec3 cam_before_input = editor.camera().position;
    ImGui::GetIO().AddInputCharacter('w');
    ImGui::GetIO().WantTextInput = true;
    ImGui::GetIO().AddKeyEvent(ImGuiKey_W, true);
    editor.tick_and_render(arena, timer);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_W, false);
    ImGui::GetIO().WantTextInput = false;
    IRIGE_CHECK(glm::length(editor.camera().position - cam_before_input) < 1e-6f);

    // Verify SunLight Active flag visually affects rendered FBO pixels
    auto read_fbo_rgb_sum = [&]() -> std::uint64_t {
        const auto& vp_fbo = editor.viewport_framebuffer();
        const int w = vp_fbo.width();
        const int h = vp_fbo.height();
        std::vector<unsigned char> buf(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u);
        vp_fbo.bind();
        irige::rhi::gl::ReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, buf.data());
        vp_fbo.unbind();
        std::uint64_t sum = 0;
        for (int y = h / 8; y < h / 2; y += 8) {
            for (int x = w / 8; x < (w * 7) / 8; x += 8) {
                const std::size_t o = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                                       static_cast<std::size_t>(x)) * 4u;
                sum += static_cast<std::uint64_t>(buf[o]) + buf[o + 1u] + buf[o + 2u];
            }
        }
        return sum;
    };
    const std::uint64_t lit_sum = read_fbo_rgb_sum();
    editor.scene().find_node(editor.scene().sun_node_id())->active = false;
    editor.tick_and_render(arena, timer);
    const std::uint64_t unlit_sum = read_fbo_rgb_sum();
    IRIGE_CHECK(lit_sum > unlit_sum + 1000u);
    editor.scene().find_node(editor.scene().sun_node_id())->active = true;
    editor.tick_and_render(arena, timer);

    // Verify EditorApp Play -> Pause -> Stop simulation & zero allocations during 10,000-entity Playing frames
    std::vector<IrigeInstanceData> pre_play_instances(10000u);
    std::array<IrigeDrawBucket, IRIGE_ECS_MESH_COUNT> pre_play_buckets{};
    const std::uint32_t pre_play_count = irige_ecs_cull_and_pack(
        editor.ecs_world(),
        nullptr,
        0u,
        pre_play_instances.data(),
        static_cast<std::uint32_t>(pre_play_instances.size()),
        pre_play_buckets.data(),
        static_cast<std::uint32_t>(pre_play_buckets.size()));
    IRIGE_CHECK(pre_play_count == 10000u);

    const float sun_pre_play = editor.scene().sun().azimuth_rad;
    const float cam_y_pre_play = editor.camera().position.y;
    const glm::vec3 player_pre_play_pos = editor.scene().find_node(editor.scene().player_node_id())->transform.position;
    editor.enter_play_mode();
    IRIGE_CHECK(editor.simulation_state() == irige::editor::SimulationState::Playing);
    IRIGE_CHECK(editor.is_follow_camera_active());
    const float cam_z_after_play_start = editor.camera().position.z;

    // Prime 1 frame so Playing button/state stabilizes (Player accelerates >0.35 m/s -> Idle->Run blend starts)
    editor.set_character_test_input(1.0f, 0.0f, true, false);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    editor.tick_and_render(arena, timer);
    IRIGE_CHECK(editor.scene().find_node(editor.scene().player_node_id())->animation.clip_index == 1);

    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_imgui_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    for (int i = 0; i < 6; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(18));
        editor.tick_and_render(arena, timer);
    }
    g_track_allocs.store(false, std::memory_order_relaxed);
    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
    IRIGE_CHECK(g_imgui_allocs.load(std::memory_order_relaxed) == 0);
    IRIGE_CHECK(std::abs(editor.scene().sun().azimuth_rad - sun_pre_play) > 0.01f);

    // Stage 6: Continue running north toward SamplePillar (z=24) -> stopped cleanly outside OBB + follow camera tracks
    for (int i = 0; i < 24; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(18));
        editor.tick_and_render(arena, timer);
    }
    const auto* player_mid_play = editor.scene().find_node(editor.scene().player_node_id());
    IRIGE_CHECK(player_mid_play != nullptr);
    IRIGE_CHECK(player_mid_play->transform.position.z < player_pre_play_pos.z - 0.5f);
    IRIGE_CHECK(player_mid_play->transform.position.z >= 24.5f);
    IRIGE_CHECK(editor.camera().position.z < cam_z_after_play_start - 0.3f);

    // Trigger jump in Play mode and verify upward displacement & non-grounded state
    const float y_before_jump = player_mid_play->transform.position.y;
    editor.set_character_test_input(0.0f, 0.0f, false, true);
    for (int i = 0; i < 4; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(18));
        editor.tick_and_render(arena, timer);
    }
    const auto* player_jumping = editor.scene().find_node(editor.scene().player_node_id());
    IRIGE_CHECK(player_jumping != nullptr);
    IRIGE_CHECK(player_jumping->transform.position.y > y_before_jump + 0.1f);
    IRIGE_CHECK(player_jumping->character_state.is_grounded == 0u);

    // Mutate swarm params during Play and verify Stop restores pre-Play swarm, camera, & Player positions
    editor.scene().swarm().sim_speed = 2.75f;
    editor.scene().swarm().frustum_culling = false;
    editor.stop_play_mode();
    IRIGE_CHECK(editor.simulation_state() == irige::editor::SimulationState::Stopped);
    IRIGE_CHECK(!editor.is_follow_camera_active());
    IRIGE_CHECK(std::abs(editor.scene().sun().azimuth_rad - sun_pre_play) < 1e-4f);
    IRIGE_CHECK(std::abs(editor.camera().position.y - cam_y_pre_play) < 1e-4f);
    const auto* player_restored = editor.scene().find_node(editor.scene().player_node_id());
    IRIGE_CHECK(player_restored != nullptr);
    IRIGE_CHECK(glm::length(player_restored->transform.position - player_pre_play_pos) < 1e-4f);
    IRIGE_CHECK(std::abs(editor.scene().swarm().sim_speed - 1.0f) < 1e-6f);
    IRIGE_CHECK(editor.scene().swarm().frustum_culling);

    std::vector<IrigeInstanceData> post_stop_instances(10000u);
    const std::uint32_t post_stop_count = irige_ecs_cull_and_pack(
        editor.ecs_world(),
        nullptr,
        0u,
        post_stop_instances.data(),
        static_cast<std::uint32_t>(post_stop_instances.size()),
        pre_play_buckets.data(),
        static_cast<std::uint32_t>(pre_play_buckets.size()));
    IRIGE_CHECK(post_stop_count == 10000u);
    IRIGE_CHECK(std::abs(post_stop_instances[0].model[12] - pre_play_instances[0].model[12]) < 1e-5f);
    IRIGE_CHECK(std::abs(post_stop_instances[0].model[14] - pre_play_instances[0].model[14]) < 1e-5f);

    // Pause check in fresh Play cycle
    editor.enter_play_mode();
    editor.toggle_pause_mode();
    IRIGE_CHECK(editor.simulation_state() == irige::editor::SimulationState::Paused);
    const float sun_at_pause = editor.scene().sun().azimuth_rad;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    editor.tick_and_render(arena, timer);
    IRIGE_CHECK(std::abs(editor.scene().sun().azimuth_rad - sun_at_pause) < 1e-6f);
    editor.stop_play_mode();

    // Verify IrigeEngineAPI get_entity_count / spawn_swarm from a native shared-library script
    auto* swarm_node = editor.scene().find_node(editor.scene().swarm_node_id());
    IRIGE_CHECK(swarm_node != nullptr);
    irige::scene::Scene::set_node_script(*swarm_node, "fixtures/irige_ecs_script_fixture");
    IRIGE_CHECK(editor.script_host().sync_node(swarm_node->id, swarm_node->script_path, true, true, true));
    IRIGE_CHECK(irige_ecs_count(editor.ecs_world()) == 512u);
    editor.script_host().unload_node(swarm_node->id);
    swarm_node->script_path[0] = '\0';

    // Stage 5: Active ImGuizmo Translate/Rotate/Scale zero-alloc verification on selected MeshInstance
    editor.select_node(editor.scene().sample_pillar_node_id());
    for (const auto gizmo_op : {
             irige::editor::GizmoOperation::Translate,
             irige::editor::GizmoOperation::Rotate,
             irige::editor::GizmoOperation::Scale}) {
        editor.set_gizmo_operation(gizmo_op);
        editor.tick_and_render(arena, timer);

        g_cpp_new_allocs.store(0, std::memory_order_relaxed);
        g_imgui_allocs.store(0, std::memory_order_relaxed);
        g_track_allocs.store(true, std::memory_order_relaxed);
        for (int i = 0; i < 4; ++i) {
            editor.tick_and_render(arena, timer);
        }
        g_track_allocs.store(false, std::memory_order_relaxed);
        IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
        IRIGE_CHECK(g_imgui_allocs.load(std::memory_order_relaxed) == 0);
    }

    // Stage 5: Viewport click-to-pick on SamplePillar screen projection + smooth camera frame (F)
    {
        const auto* pillar = editor.scene().find_node(editor.scene().sample_pillar_node_id());
        IRIGE_CHECK(pillar != nullptr);
        const float aspect = static_cast<float>(editor.viewport_framebuffer().width()) /
                             static_cast<float>(std::max(1, editor.viewport_framebuffer().height()));
        const glm::mat4 vp = editor.camera().projection_matrix(aspect) * editor.camera().view_matrix();
        const glm::vec4 target_world{
            pillar->transform.position.x,
            pillar->transform.position.y + 4.0f,
            pillar->transform.position.z,
            1.0f,
        };
        const glm::vec4 clip = vp * target_world;
        IRIGE_CHECK(clip.w > 0.1f);
        const glm::vec2 ndc{clip.x / clip.w, clip.y / clip.w};
        const glm::vec2 rect_min{0.0f, 0.0f};
        const glm::vec2 rect_size{960.0f, 540.0f};
        const glm::vec2 screen_pt{
            rect_min.x + (ndc.x * 0.5f + 0.5f) * rect_size.x,
            rect_min.y + (0.5f - ndc.y * 0.5f) * rect_size.y,
        };
        editor.select_node(editor.scene().terrain_node_id());
        const irige::scene::NodeId picked = editor.pick_viewport_point(screen_pt, rect_min, rect_size);
        IRIGE_CHECK(picked == pillar->id);
        editor.select_node(picked);

        const float dist_before = glm::length(editor.camera().position - glm::vec3(target_world));
        editor.frame_selected_node();
        for (int i = 0; i < 16; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(18));
            editor.tick_and_render(arena, timer);
        }
        const float dist_after = glm::length(editor.camera().position - glm::vec3(target_world));
        IRIGE_CHECK(dist_after < dist_before);
    }

    // Stage 5: Live EditorApp Save -> New -> Load & Project Switching round-trip
    {
        const fs::path scene_tmp = fs::temp_directory_path(ec) / "irige_stage5_live_test.irige";
        fs::remove(scene_tmp, ec);

        auto* pillar = editor.scene().find_node(editor.scene().sample_pillar_node_id());
        IRIGE_CHECK(pillar != nullptr);
        pillar->transform.position.x = 17.25f;
        editor.scene().sun().shadow_bias = 0.0021f;
        IRIGE_CHECK(editor.save_scene(scene_tmp));
        IRIGE_CHECK(!editor.scene_dirty());

        IRIGE_CHECK(editor.new_scene());
        IRIGE_CHECK(editor.scene().find_node(editor.scene().sample_pillar_node_id())->transform.position.x < 1.0f);

        IRIGE_CHECK(editor.load_scene(scene_tmp));
        const auto* reloaded_pillar = editor.scene().find_node(editor.scene().sample_pillar_node_id());
        IRIGE_CHECK(reloaded_pillar != nullptr);
        IRIGE_CHECK(std::abs(reloaded_pillar->transform.position.x - 17.25f) < 1e-4f);
        IRIGE_CHECK(std::abs(editor.scene().sun().shadow_bias - 0.0021f) < 1e-6f);
        IRIGE_CHECK(reloaded_pillar->model_cache_idx >= 0);

        const fs::path proj_tmp = fs::temp_directory_path(ec) / "irige_stage5_live_proj";
        fs::remove_all(proj_tmp, ec);
        irige::editor::ProjectManifest pm_manifest{};
        std::string pm_err;
        IRIGE_CHECK(irige::editor::ProjectManager::create_project(
            proj_tmp, "LiveSwitchTest", project_root / "assets", pm_manifest, pm_err));
        IRIGE_CHECK(editor.switch_project(pm_manifest));
        IRIGE_CHECK(editor.active_project().name == "LiveSwitchTest");
        editor.tick_and_render(arena, timer);
        IRIGE_CHECK(editor.last_draw_calls() >= 4u);

        fs::remove(scene_tmp, ec);
        fs::remove_all(proj_tmp, ec);
    }
    fs::remove(test_history_file, ec);

    // Stage 7: Profiler tab active zero-alloc verification (Stopped + Playing)
    {
        editor.new_scene();
        editor.select_bottom_tab(irige::editor::BottomTab::Profiler);
        for (int i = 0; i < 10; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(18));
            editor.tick_and_render(arena, timer);
        }
        IRIGE_CHECK(editor.profiler().stats(irige::core::ProfilePass::TotalFrame).smoothed_ms > 0.0);
        IRIGE_CHECK(editor.profiler().stats(irige::core::ProfilePass::Audio).smoothed_ms > 0.0);
        IRIGE_CHECK(editor.profiler().stats(irige::core::ProfilePass::ShadowPass).smoothed_ms > 0.0);
        IRIGE_CHECK(editor.profiler().stats(irige::core::ProfilePass::ColorPass).smoothed_ms > 0.0);
        IRIGE_CHECK(editor.profiler().stats(irige::core::ProfilePass::EditorUi).smoothed_ms > 0.0);
        IRIGE_CHECK(!editor.audio_engine().is_node_playing(editor.scene().beacon_audio_node_id()));

        g_cpp_new_allocs.store(0, std::memory_order_relaxed);
        g_imgui_allocs.store(0, std::memory_order_relaxed);
        g_track_allocs.store(true, std::memory_order_relaxed);
        for (int i = 0; i < 6; ++i) {
            editor.tick_and_render(arena, timer);
        }
        g_track_allocs.store(false, std::memory_order_relaxed);
        IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
        IRIGE_CHECK(g_imgui_allocs.load(std::memory_order_relaxed) == 0);

        editor.enter_play_mode();
        IRIGE_CHECK(editor.audio_engine().is_node_playing(editor.scene().beacon_audio_node_id()));
        editor.set_character_test_input(1.0f, 0.0f, false, false);
        for (int i = 0; i < 10; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(18));
            editor.tick_and_render(arena, timer);
        }
        IRIGE_CHECK(editor.profiler().stats(irige::core::ProfilePass::EcsStep).smoothed_ms > 0.0);
        IRIGE_CHECK(editor.profiler().stats(irige::core::ProfilePass::Physics).smoothed_ms > 0.0);
        IRIGE_CHECK(editor.profiler().stats(irige::core::ProfilePass::Audio).smoothed_ms > 0.0);

        g_cpp_new_allocs.store(0, std::memory_order_relaxed);
        g_imgui_allocs.store(0, std::memory_order_relaxed);
        g_track_allocs.store(true, std::memory_order_relaxed);
        for (int i = 0; i < 6; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(18));
            editor.tick_and_render(arena, timer);
        }
        g_track_allocs.store(false, std::memory_order_relaxed);
        IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
        IRIGE_CHECK(g_imgui_allocs.load(std::memory_order_relaxed) == 0);
        editor.stop_play_mode();
        IRIGE_CHECK(!editor.audio_engine().is_node_playing(editor.scene().beacon_audio_node_id()));

        // Stage 11: Live mipmap bias updates + background async streaming inside EditorApp
        IRIGE_CHECK(editor.render_pipeline().total_vram_bytes() > 0u);
        IRIGE_CHECK(editor.render_pipeline().texture_vram_bytes() > 0u);

        editor.render_pipeline().set_texture_quality(irige::rhi::TextureQuality::Ultra);
        const auto* pillar_node_vram = editor.scene().find_node(editor.scene().sample_pillar_node_id());
        IRIGE_CHECK(pillar_node_vram != nullptr);
        const auto* pillar_gpu_vram = editor.cached_model(pillar_node_vram->model_cache_idx);
        IRIGE_CHECK(pillar_gpu_vram != nullptr && !pillar_gpu_vram->textures.empty());
        IRIGE_CHECK(pillar_gpu_vram->textures[0].base_level() == 0);

        editor.render_pipeline().set_texture_quality(irige::rhi::TextureQuality::Low);
        IRIGE_CHECK(pillar_gpu_vram->textures[0].base_level() == 2);
        IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

        const fs::path streamed_char_copy = fs::temp_directory_path(ec) / "irige_stage11_streamed_char.glb";
        IRIGE_CHECK(fs::copy_file(
            project_root / "assets" / "models" / "sample_character.glb",
            streamed_char_copy,
            fs::copy_options::overwrite_existing,
            ec));

        const auto stream_id = editor.scene().add_node(
            "StreamedHero", irige::scene::NodeType::MeshInstance, editor.scene().root_id());
        IRIGE_CHECK(stream_id != irige::scene::kInvalidNodeId);
        auto* stream_node = editor.scene().find_node(stream_id);
        IRIGE_CHECK(stream_node != nullptr);
        IRIGE_CHECK(editor.render_pipeline().request_node_model_async(
            *stream_node, streamed_char_copy.string(), &editor.runtime()));
        IRIGE_CHECK(stream_node->model_cache_idx == -1);

        for (int f = 0; f < 60 && editor.render_pipeline().asset_streamer().pending_count() > 0u; ++f) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            editor.tick_and_render(arena, timer);
        }
        IRIGE_CHECK(editor.render_pipeline().asset_streamer().pending_count() == 0u);
        IRIGE_CHECK(stream_node->model_cache_idx >= 0);
        const auto* streamed_gpu = editor.cached_model(stream_node->model_cache_idx);
        IRIGE_CHECK(streamed_gpu != nullptr && streamed_gpu->is_skinned());
        IRIGE_CHECK(editor.runtime().find_animation_player(stream_id) != nullptr);

        // Re-verify 0 C++ and 0 ImGui allocs in Stopped mode with Profiler/VRAM tab open after streaming
        for (int i = 0; i < 6; ++i) {
            editor.tick_and_render(arena, timer);
        }
        g_cpp_new_allocs.store(0, std::memory_order_relaxed);
        g_imgui_allocs.store(0, std::memory_order_relaxed);
        g_track_allocs.store(true, std::memory_order_relaxed);
        for (int i = 0; i < 6; ++i) {
            editor.tick_and_render(arena, timer);
        }
        g_track_allocs.store(false, std::memory_order_relaxed);
        IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
        IRIGE_CHECK(g_imgui_allocs.load(std::memory_order_relaxed) == 0);

        IRIGE_CHECK(editor.scene().remove_node(stream_id));
        editor.runtime().sync_all_animations(false);
        editor.runtime().sync_physics_colliders();
        fs::remove(streamed_char_copy, ec);
    }

    // Stage 10: EditorApp Undo/Redo (zero heap allocs, Play isolation, clear on New Scene)
    {
        IRIGE_CHECK(editor.new_scene());
        IRIGE_CHECK(!editor.can_undo());
        IRIGE_CHECK(!editor.can_redo());

        const auto base_count = editor.scene().node_count();
        const auto pillar_id = editor.scene().sample_pillar_node_id();
        const float pillar_orig_x = editor.scene().find_node(pillar_id)->transform.position.x;

        const auto added_id = editor.scene().add_node(
            "UndoProp", irige::scene::NodeType::Empty, editor.scene().root_id());
        IRIGE_CHECK(added_id != irige::scene::kInvalidNodeId);
        editor.select_node(added_id);
        editor.record_undo("Add UndoProp");

        editor.scene().find_node(pillar_id)->transform.position.x = pillar_orig_x + 11.5f;
        editor.select_node(pillar_id);
        editor.record_undo("Move Pillar");

        IRIGE_CHECK(editor.can_undo());
        IRIGE_CHECK(!editor.can_redo());
        IRIGE_CHECK(editor.undo_stack().undo_count() == 2u);

        // Disabled during Play Mode
        editor.enter_play_mode();
        IRIGE_CHECK(!editor.can_undo());
        IRIGE_CHECK(!editor.undo());
        IRIGE_CHECK(!editor.redo());
        editor.stop_play_mode();
        IRIGE_CHECK(editor.can_undo());

        // Steady-state Undo/Redo must allocate 0 heap blocks
        g_cpp_new_allocs.store(0, std::memory_order_relaxed);
        g_track_allocs.store(true, std::memory_order_relaxed);
        IRIGE_CHECK(editor.undo());  // Revert Move Pillar
        IRIGE_CHECK(std::abs(editor.scene().find_node(pillar_id)->transform.position.x - pillar_orig_x) < 1e-4f);
        IRIGE_CHECK(editor.selected_node_id() == added_id);

        IRIGE_CHECK(editor.undo());  // Revert Add UndoProp
        IRIGE_CHECK(editor.scene().node_count() == base_count);
        IRIGE_CHECK(!editor.can_undo());
        IRIGE_CHECK(editor.can_redo());

        IRIGE_CHECK(editor.redo());  // Redo Add UndoProp
        IRIGE_CHECK(editor.scene().node_count() == base_count + 1u);
        IRIGE_CHECK(editor.redo());  // Redo Move Pillar
        g_track_allocs.store(false, std::memory_order_relaxed);
        IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
        IRIGE_CHECK(std::abs(editor.scene().find_node(pillar_id)->transform.position.x - (pillar_orig_x + 11.5f)) < 1e-4f);
        IRIGE_CHECK(!editor.can_redo());

        // New scene resets stack cleanly
        IRIGE_CHECK(editor.new_scene());
        IRIGE_CHECK(!editor.can_undo());
        IRIGE_CHECK(!editor.can_redo());
    }

    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);
    editor.shutdown();

    // Stage 10: Editor-free Direct-to-Backbuffer Standalone RenderPipeline + EngineRuntime Play Loop (0 allocs)
    {
        auto standalone_pipe = std::make_unique<irige::rhi::RenderPipeline>();
        irige::rhi::RenderPipelineInitDesc pdesc{};
        pdesc.proc_loader = glfwGetProcAddress;
        pdesc.exe_dir = exe_dir;
        pdesc.project_root = project_root;
        pdesc.engine_root = project_root;
        pdesc.use_offscreen_fbo = false;
        pdesc.initial_shadow_res = irige::rhi::shadow_resolution_for_preset(irige::rhi::QualityPreset::Low);
        pdesc.texture_budget = irige::rhi::make_texture_budget_for_preset(irige::rhi::QualityPreset::Low);
        IRIGE_CHECK(standalone_pipe->init(pdesc));
        IRIGE_CHECK(standalone_pipe->shadow_pass().resolution() == 1024);
        IRIGE_CHECK(standalone_pipe->texture_budget().quality == irige::rhi::TextureQuality::Low);
        IRIGE_CHECK(standalone_pipe->renderer() != nullptr);
        IRIGE_CHECK(!standalone_pipe->viewport_framebuffer().is_valid());

        auto standalone_rt = std::make_unique<irige::runtime::EngineRuntime>();
        irige::runtime::RuntimeHooks hooks{};
        hooks.force_null_audio = true;
        standalone_pipe->fill_runtime_hooks(hooks);
        IRIGE_CHECK(standalone_rt->init(
            exe_dir, project_root, project_root, irige::rhi::QualityPreset::Low, hooks));
        standalone_rt->setup_starter_scene();
        standalone_rt->enter_play_mode();
        standalone_rt->set_character_test_input(1.0f, 0.0f, true, false);

        irige::core::FrameProfiler pipe_profiler;
        irige::runtime::RuntimeControlInput ctrl{};
        // Warm 2 frames
        for (int i = 0; i < 2; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(18));
            timer.tick();
            arena.reset();
            standalone_rt->step(timer, ctrl, &pipe_profiler);
            (void)standalone_pipe->render_backbuffer(*standalone_rt, arena, 320, 240, &pipe_profiler);
        }

        g_cpp_new_allocs.store(0, std::memory_order_relaxed);
        g_track_allocs.store(true, std::memory_order_relaxed);
        irige::rhi::RenderStats bb_stats{};
        for (int i = 0; i < 6; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(18));
            timer.tick();
            pipe_profiler.begin_frame();
            arena.reset();
            standalone_rt->step(timer, ctrl, &pipe_profiler);
            (void)standalone_pipe->pump_streaming_uploads(standalone_rt.get(), 1u);
            bb_stats = standalone_pipe->render_backbuffer(*standalone_rt, arena, 320, 240, &pipe_profiler);
            pipe_profiler.end_frame();
        }
        g_track_allocs.store(false, std::memory_order_relaxed);
        IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
        IRIGE_CHECK(bb_stats.draw_calls == 8u);
        IRIGE_CHECK(bb_stats.total_entities == 10000u);
        IRIGE_CHECK(pipe_profiler.stats(irige::core::ProfilePass::ShadowPass).raw_ms > 0.0);
        IRIGE_CHECK(pipe_profiler.stats(irige::core::ProfilePass::ColorPass).raw_ms > 0.0);
        IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

        standalone_rt->shutdown();
        standalone_pipe->shutdown();
    }

    renderer.reset();
    glfwDestroyWindow(window);
    glfwTerminate();

    std::cout << "[PASS] test_rhi_fbo_and_editor\n";
    return 0;
}

int test_scene_serialization(const std::filesystem::path& project_root) {
    namespace fs = std::filesystem;
    std::error_code ec;

    // 1. Transform YXZ matrix + parent-child inverse decomposition round-trip check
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

    // 2. Scene save -> load round-trip with hierarchy, MeshInstance, shadows, swarm, camera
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

    // 3. Built-in default starter scene loads cleanly
    irige::scene::Scene default_scene;
    irige::scene::Camera default_cam;
    IRIGE_CHECK(irige::scene::SceneSerializer::load(
        project_root / "assets" / "scenes" / "default.irige", default_scene, default_cam, ser_err));
    IRIGE_CHECK(default_scene.node_count() == 8u);
    IRIGE_CHECK(default_scene.find_node(default_scene.player_node_id()) != nullptr);
    IRIGE_CHECK(default_scene.find_node(default_scene.beacon_audio_node_id()) != nullptr);

    // 4. Backwards compatibility: Stage 5 scene without CharacterBody3D/AudioSource3D loads cleanly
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

    // 5. Error handling keeps caller scene intact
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

int test_viewport_picking() {
    irige::scene::Scene scene;
    scene.reset_default(irige::rhi::QualityPreset::Low);
    auto* pillar = scene.find_node(scene.sample_pillar_node_id());
    IRIGE_CHECK(pillar != nullptr);
    pillar->transform.position = glm::vec3{0.0f, 0.0f, -20.0f};
    pillar->transform.scale = glm::vec3{1.0f, 1.0f, 1.0f};

    struct TestBoundsCtx {
        irige::scene::NodeId pillar_id{0};
    } bounds_ctx{pillar->id};

    auto lookup_cb = [](const irige::scene::SceneNode& node, void* ctx) noexcept -> irige::scene::LocalBounds {
        const auto* c = static_cast<const TestBoundsCtx*>(ctx);
        if (node.id == c->pillar_id) {
            return irige::scene::LocalBounds{
                glm::vec3{-0.7f, 0.0f, -0.7f},
                glm::vec3{0.7f, 3.2f, 0.7f},
                true,
            };
        }
        return irige::scene::LocalBounds{};
    };

    irige::scene::Camera cam;
    cam.position = glm::vec3{0.0f, 1.5f, 0.0f};
    cam.yaw_deg = -90.0f;
    cam.pitch_deg = 0.0f;
    const glm::mat4 view = cam.view_matrix();
    const glm::mat4 proj = cam.projection_matrix(1.0f);

    // Center pixel hits SamplePillar directly
    const irige::scene::Ray center_ray = irige::scene::screen_point_to_ray(
        glm::vec2{400.0f, 400.0f}, glm::vec2{0.0f, 0.0f}, glm::vec2{800.0f, 800.0f}, view, proj);
    IRIGE_CHECK(std::abs(center_ray.direction.z + 1.0f) < 1e-4f);

    irige::scene::PickResult hit = irige::scene::pick_scene_node(
        scene, center_ray, lookup_cb, &bounds_ctx, scene.camera_node_id());
    IRIGE_CHECK(hit.hit && hit.node_id == pillar->id);

    // Overlapping closer Empty proxy wins until deactivated
    const irige::scene::NodeId front_id = scene.add_node("FrontProxy", irige::scene::NodeType::Empty);
    auto* front = scene.find_node(front_id);
    IRIGE_CHECK(front != nullptr);
    front->transform.position = glm::vec3{0.0f, 1.5f, -10.0f};
    hit = irige::scene::pick_scene_node(scene, center_ray, lookup_cb, &bounds_ctx, scene.camera_node_id());
    IRIGE_CHECK(hit.hit && hit.node_id == front_id);
    front->active = false;

    // Rotated OBB test: rotate pillar 45 deg around Y so local diagonal misses an axis-aligned corner check
    pillar->transform.position = glm::vec3{0.0f, 0.0f, -10.0f};
    pillar->transform.rotation_deg = glm::vec3{0.0f, 45.0f, 0.0f};
    float dummy_t = 0.0f;
    const irige::scene::Ray vertical_corner_ray{glm::vec3{0.65f, 10.0f, -9.35f}, glm::vec3{0.0f, -1.0f, 0.0f}};
    IRIGE_CHECK(!irige::scene::intersect_ray_obb(
        vertical_corner_ray,
        scene.world_matrix(pillar->id),
        glm::vec3{-0.7f, 0.0f, -0.7f},
        glm::vec3{0.7f, 3.2f, 0.7f},
        dummy_t));

    // Ray pointing into empty sky (away from SunLight at origin) misses cleanly
    const irige::scene::Ray sky_ray{glm::vec3{-50.0f, 20.0f, 0.0f}, glm::normalize(glm::vec3{-1.0f, 1.0f, 0.0f})};
    hit = irige::scene::pick_scene_node(scene, sky_ray, lookup_cb, &bounds_ctx, scene.camera_node_id());
    IRIGE_CHECK(!hit.hit && hit.node_id == irige::scene::kInvalidNodeId);

    // Proxy picking on SunLight and EntitySwarm
    auto* sun_node = scene.find_node(scene.sun_node_id());
    IRIGE_CHECK(sun_node != nullptr);
    const irige::scene::Ray sun_ray{sun_node->transform.position + glm::vec3{0.0f, 0.0f, 8.0f}, glm::vec3{0.0f, 0.0f, -1.0f}};
    hit = irige::scene::pick_scene_node(scene, sun_ray, lookup_cb, &bounds_ctx, scene.camera_node_id());
    IRIGE_CHECK(hit.hit && hit.node_id == sun_node->id);

    auto* swarm_proxy = scene.find_node(scene.swarm_node_id());
    IRIGE_CHECK(swarm_proxy != nullptr);
    swarm_proxy->transform.position = glm::vec3{25.0f, 5.0f, 0.0f};
    const irige::scene::Ray swarm_ray{swarm_proxy->transform.position + glm::vec3{0.0f, 0.0f, 8.0f}, glm::vec3{0.0f, 0.0f, -1.0f}};
    hit = irige::scene::pick_scene_node(scene, swarm_ray, lookup_cb, &bounds_ctx, scene.camera_node_id());
    IRIGE_CHECK(hit.hit && hit.node_id == swarm_proxy->id);

    // Tight capsule bounds picking on CharacterBody3D (Player)
    auto* player = scene.find_node(scene.player_node_id());
    IRIGE_CHECK(player != nullptr);
    player->transform.position = glm::vec3{-20.0f, 3.0f, 15.0f};
    const irige::scene::Ray player_ray{
        glm::vec3{-20.0f, 3.9f, 22.0f},
        glm::vec3{0.0f, 0.0f, -1.0f},
    };
    hit = irige::scene::pick_scene_node(scene, player_ray, lookup_cb, &bounds_ctx, scene.camera_node_id());
    IRIGE_CHECK(hit.hit && hit.node_id == player->id);

    // Proxy bounds picking on AudioSource3D (BeaconAudio)
    auto* beacon = scene.find_node(scene.beacon_audio_node_id());
    IRIGE_CHECK(beacon != nullptr);
    beacon->transform.position = glm::vec3{35.0f, 8.0f, -15.0f};
    const irige::scene::Ray beacon_ray{
        beacon->transform.position + glm::vec3{0.0f, 0.0f, 6.0f},
        glm::vec3{0.0f, 0.0f, -1.0f},
    };
    hit = irige::scene::pick_scene_node(scene, beacon_ray, lookup_cb, &bounds_ctx, scene.camera_node_id());
    IRIGE_CHECK(hit.hit && hit.node_id == beacon->id);

    std::cout << "[PASS] test_viewport_picking\n";
    return 0;
}

int test_project_manager(const std::filesystem::path& project_root) {
    namespace fs = std::filesystem;
    std::error_code ec;

    const fs::path tmp_proj = fs::temp_directory_path(ec) / "irige_pm_scaffold_test";
    const fs::path tmp_hist = fs::temp_directory_path(ec) / "irige_pm_recent_test.txt";
    fs::remove_all(tmp_proj, ec);
    fs::remove(tmp_hist, ec);

    irige::editor::ProjectManifest created{};
    std::string err;
    IRIGE_CHECK(irige::editor::ProjectManager::create_project(
        tmp_proj, "SampleStage5Game", project_root / "assets", created, err));
    IRIGE_CHECK(fs::exists(tmp_proj / "project.irige", ec));
    IRIGE_CHECK(fs::exists(tmp_proj / "scenes" / "main.irige", ec));
    IRIGE_CHECK(fs::is_directory(tmp_proj / "assets" / "models", ec));
    IRIGE_CHECK(fs::exists(tmp_proj / "assets" / "models" / "sample_pillar.glb", ec));
    IRIGE_CHECK(fs::exists(tmp_proj / "assets" / "models" / "sample_character.glb", ec));
    IRIGE_CHECK(fs::exists(tmp_proj / "assets" / "audio" / "beacon_chime.wav", ec));
    IRIGE_CHECK(fs::exists(tmp_proj / "assets" / "audio" / "ambient_pad.wav", ec));
    IRIGE_CHECK(fs::is_directory(tmp_proj / "scripts", ec));

    irige::editor::ProjectManifest reloaded{};
    IRIGE_CHECK(irige::editor::ProjectManager::load_manifest(tmp_proj, reloaded, err));
    IRIGE_CHECK(reloaded.name == "SampleStage5Game");
    IRIGE_CHECK(reloaded.main_scene == "scenes/main.irige");

    irige::scene::Scene main_scene;
    irige::scene::Camera main_cam;
    IRIGE_CHECK(irige::scene::SceneSerializer::load(tmp_proj / reloaded.main_scene, main_scene, main_cam, err));
    IRIGE_CHECK(main_scene.node_count() == 8u);

    // Recent projects deduplication + reload
    irige::editor::ProjectManager::add_recent(tmp_hist, reloaded);
    irige::editor::ProjectManager::add_recent(tmp_hist, irige::editor::ProjectManager::starter_project(project_root));
    irige::editor::ProjectManager::add_recent(tmp_hist, reloaded);
    const auto recents = irige::editor::ProjectManager::load_recent(tmp_hist);
    IRIGE_CHECK(recents.size() == 2u);
    IRIGE_CHECK(recents[0].name == "SampleStage5Game");

    // Missing manifest fails gracefully
    irige::editor::ProjectManifest bad{};
    IRIGE_CHECK(!irige::editor::ProjectManager::load_manifest(tmp_proj / "missing_dir", bad, err));
    IRIGE_CHECK(!err.empty());

    fs::remove_all(tmp_proj, ec);
    fs::remove(tmp_hist, ec);
    std::cout << "[PASS] test_project_manager\n";
    return 0;
}

int test_physics_spatial_hash_and_character() {
    IrigePhysicsWorld* world = irige_physics_create(0u);
    IRIGE_CHECK(world != nullptr);
    IRIGE_CHECK(irige_physics_collider_count(world) == 0u);

    const IrigeTerrainParams tparams{360.0f, 48.0f, 1337u, 4u};
    const float pillar_h = irige_terrain_sample_height(0.0f, 24.0f, &tparams);
    const float obb_center[3]{0.0f, pillar_h + 5.0f, 24.0f};
    const float obb_half[3]{1.5f, 5.0f, 1.5f};
    const float obb_basis[9]{
        1.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 1.0f,
    };
    IRIGE_CHECK(irige_physics_add_obb_collider(world, obb_center, obb_half, obb_basis) == 1);
    irige_physics_rebuild_grid(world);
    IRIGE_CHECK(irige_physics_collider_count(world) == 1u);

    const float start_ground = irige_terrain_sample_height(0.0f, 32.0f, &tparams);
    IrigeCharacterState ch{};
    ch.position[0] = 0.0f;
    ch.position[1] = start_ground + 3.0f;
    ch.position[2] = 32.0f;
    ch.floor_normal[1] = 1.0f;

    IrigeCharacterInput in{};
    in.dt = 1.0f / 60.0f;
    in.move_speed = 7.0f;
    in.sprint_speed = 12.0f;
    in.jump_velocity = 8.5f;
    in.gravity = 22.0f;
    in.max_slope_deg = 45.0f;
    in.capsule_radius = 0.42f;
    in.capsule_height = 1.80f;
    in.terrain_world_size = tparams.world_size;
    in.terrain_max_height = tparams.max_height;
    in.terrain_seed = tparams.seed;
    in.terrain_octaves = tparams.octaves;

    // 1. Gravity + terrain grounding with zero C++ heap allocations
    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    for (int i = 0; i < 120; ++i) {
        irige_physics_step_character(world, &in, &ch);
    }
    g_track_allocs.store(false, std::memory_order_relaxed);
    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
    IRIGE_CHECK(ch.is_grounded == 1u);
    IRIGE_CHECK(std::abs(ch.position[1] - start_ground) < 0.05f);

    // 2. Jump & gravity recovery
    in.jump_pressed = 1u;
    irige_physics_step_character(world, &in, &ch);
    IRIGE_CHECK(ch.velocity[1] > 5.0f);
    IRIGE_CHECK(ch.is_grounded == 0u);
    in.jump_pressed = 0u;
    for (int i = 0; i < 80; ++i) {
        irige_physics_step_character(world, &in, &ch);
    }
    IRIGE_CHECK(ch.is_grounded == 1u);

    // 3. Sprint north into OBB collider (face at z=25.5, radius=0.42 -> must stop near z>=25.88)
    in.move_dir_xz[0] = 0.0f;
    in.move_dir_xz[1] = -1.0f;
    in.sprint = 1u;
    for (int i = 0; i < 90; ++i) {
        irige_physics_step_character(world, &in, &ch);
    }
    IRIGE_CHECK(ch.position[2] < 29.0f);
    IRIGE_CHECK(ch.position[2] >= 25.80f);

    // 4. Diagonal movement slides cleanly along +X
    in.move_dir_xz[0] = 0.7071f;
    in.move_dir_xz[1] = -0.7071f;
    for (int i = 0; i < 30; ++i) {
        irige_physics_step_character(world, &in, &ch);
    }
    IRIGE_CHECK(ch.position[0] > 0.25f);

    // 5. Spring-arm raycast clamps safely in front of OBB collider
    const float ray_origin[3]{0.0f, pillar_h + 2.0f, 28.0f};
    const float ray_dir[3]{0.0f, 0.0f, -1.0f};
    const float clamped_arm = irige_physics_raycast_spring_arm(
        world, ray_origin, ray_dir, 10.0f, 0.25f,
        tparams.world_size, tparams.max_height, tparams.seed, tparams.octaves);
    IRIGE_CHECK(clamped_arm > 1.5f && clamped_arm < 2.6f);

    // 6. Verify cached L2 heightmap sync in physics world preserves zero-alloc & accuracy
    irige_physics_sync_heightmap(world, tparams.world_size, tparams.max_height, tparams.seed, tparams.octaves);
    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    for (int i = 0; i < 30; ++i) {
        irige_physics_step_character(world, &in, &ch);
    }
    g_track_allocs.store(false, std::memory_order_relaxed);
    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
    const float cached_arm = irige_physics_raycast_spring_arm(
        world, ray_origin, ray_dir, 10.0f, 0.25f,
        tparams.world_size, tparams.max_height, tparams.seed, tparams.octaves);
    IRIGE_CHECK(cached_arm > 1.5f && cached_arm < 2.6f);

    irige_physics_destroy(world);
    std::cout << "[PASS] test_physics_spatial_hash_and_character\n";
    return 0;
}

int test_frame_profiler_and_heightmap_ffi() {
    irige::core::FrameProfiler profiler;
    IRIGE_CHECK(profiler.frame_count() == 0);

    // Zero allocations during profiling begin/scope/end cycles
    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    for (int f = 0; f < 5; ++f) {
        profiler.begin_frame();
        {
            irige::core::ScopedProfilePass ecs_scope(&profiler, irige::core::ProfilePass::EcsStep);
            profiler.add_sample(irige::core::ProfilePass::CullAndPack, 0.25);
            profiler.add_sample(irige::core::ProfilePass::CullAndPack, 0.35);
            profiler.add_sample(irige::core::ProfilePass::ShadowPass, 1.5);
            profiler.add_sample(irige::core::ProfilePass::ColorPass, 2.2);
            profiler.add_sample(irige::core::ProfilePass::ColorPass, -5.0);  // Ignored
            profiler.add_sample(irige::core::ProfilePass::Physics, std::numeric_limits<double>::quiet_NaN());  // Ignored
        }
        profiler.end_frame();
    }
    g_track_allocs.store(false, std::memory_order_relaxed);
    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
    IRIGE_CHECK(profiler.frame_count() == 5u);
    IRIGE_CHECK(std::abs(profiler.stats(irige::core::ProfilePass::CullAndPack).raw_ms - 0.60) < 1e-6);
    IRIGE_CHECK(std::abs(profiler.stats(irige::core::ProfilePass::ShadowPass).smoothed_ms - 1.5) < 1e-6);
    IRIGE_CHECK(std::abs(profiler.stats(irige::core::ProfilePass::ColorPass).peak_ms - 2.2) < 1e-6);
    IRIGE_CHECK(profiler.stats(irige::core::ProfilePass::Physics).raw_ms == 0.0);

    profiler.reset();
    IRIGE_CHECK(profiler.frame_count() == 0u);
    IRIGE_CHECK(profiler.stats(irige::core::ProfilePass::ShadowPass).peak_ms == 0.0);

    // Heightmap sync C11 ABI checks (null safety + zero C++ allocs)
    irige_ecs_sync_heightmap(nullptr, 360.0f, 48.0f, 1337u, 4u);
    irige_physics_sync_heightmap(nullptr, 360.0f, 48.0f, 1337u, 4u);

    IrigeEcsWorld* ecs = irige_ecs_create(64u);
    IrigePhysicsWorld* phys = irige_physics_create(16u);
    IRIGE_CHECK(ecs != nullptr && phys != nullptr);
    irige_ecs_spawn_grid(ecs, 32u, 360.0f, 48.0f, 1337u, 4u, 7u);

    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    irige_ecs_sync_heightmap(ecs, 360.0f, 48.0f, 1337u, 4u);
    irige_physics_sync_heightmap(phys, 360.0f, 48.0f, 1337u, 4u);
    irige_ecs_step(ecs, 1.0f / 60.0f, 150.0f, 1.0f, 360.0f, 48.0f, 1337u);
    g_track_allocs.store(false, std::memory_order_relaxed);
    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);

    irige_physics_destroy(phys);
    irige_ecs_destroy(ecs);
    std::cout << "[PASS] test_frame_profiler_and_heightmap_ffi\n";
    return 0;
}

int test_audio_engine_null_backend(const std::filesystem::path& project_root) {
    namespace fs = std::filesystem;

    irige::audio::AudioEngine engine;
    irige::audio::AudioEngineInitDesc desc{};
    desc.force_null_backend = true;
    IRIGE_CHECK(engine.init(desc));
    IRIGE_CHECK(engine.is_initialized());
    IRIGE_CHECK(engine.is_null_backend());

    irige::scene::Scene scene;
    scene.reset_default(irige::rhi::QualityPreset::Low);
    auto* beacon = scene.find_node(scene.beacon_audio_node_id());
    IRIGE_CHECK(beacon != nullptr);

    const fs::path beacon_wav = project_root / "assets" / "audio" / "beacon_chime.wav";
    const fs::path ambient_wav = project_root / "assets" / "audio" / "ambient_pad.wav";
    IRIGE_CHECK(engine.sync_node_source(*beacon, beacon_wav.string()));
    IRIGE_CHECK(engine.is_node_loaded(beacon->id));
    IRIGE_CHECK(!engine.is_node_failed(beacon->id));

    const auto amb_id = scene.add_node("TestAmbient", irige::scene::NodeType::AudioSource3D, scene.root_id());
    IRIGE_CHECK(amb_id != irige::scene::kInvalidNodeId);
    auto* amb = scene.find_node(amb_id);
    IRIGE_CHECK(amb != nullptr);
    irige::scene::Scene::set_node_audio(*amb, "assets/audio/ambient_pad.wav");
    amb->audio.looping = true;
    amb->audio.spatialized = false;
    amb->audio.autoplay = false;
    IRIGE_CHECK(engine.sync_node_source(*amb, ambient_wav.string()));
    IRIGE_CHECK(engine.loaded_source_count() == 2u);

    // Missing / invalid clip fails gracefully without crashing or breaking healthy slots
    const auto bad_id = scene.add_node("MissingAudio", irige::scene::NodeType::AudioSource3D, scene.root_id());
    auto* bad = scene.find_node(bad_id);
    IRIGE_CHECK(bad != nullptr);
    irige::scene::Scene::set_node_audio(*bad, "assets/audio/does_not_exist.wav");
    IRIGE_CHECK(!engine.sync_node_source(*bad, (project_root / bad->audio.audio_path).string()));
    IRIGE_CHECK(engine.is_node_failed(bad_id));
    IRIGE_CHECK(!engine.is_node_loaded(bad_id));
    IRIGE_CHECK(engine.loaded_source_count() == 2u);

    // Autoplay + Pause + Resume + Stop lifecycle
    engine.start_autoplay(scene);
    IRIGE_CHECK(engine.is_node_playing(beacon->id));
    IRIGE_CHECK(!engine.is_node_playing(amb_id));
    IRIGE_CHECK(engine.play_node(amb_id));
    IRIGE_CHECK(engine.playing_source_count() == 2u);

    engine.pause_all();
    IRIGE_CHECK(!engine.is_node_playing(beacon->id));
    IRIGE_CHECK(!engine.is_node_playing(amb_id));
    IRIGE_CHECK(engine.playing_source_count() == 0u);

    engine.resume_all();
    IRIGE_CHECK(engine.is_node_playing(beacon->id));
    IRIGE_CHECK(engine.is_node_playing(amb_id));
    IRIGE_CHECK(engine.playing_source_count() == 2u);

    // 3D listener + source updates keep strictly zero C++ heap allocations
    engine.set_master_volume(0.8f);
    IRIGE_CHECK(std::abs(engine.master_volume() - 0.8f) < 1e-5f);
    engine.set_muted(true);
    IRIGE_CHECK(engine.is_muted());
    engine.set_muted(false);

    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    for (int i = 0; i < 8; ++i) {
        engine.update(
            scene,
            glm::vec3{0.0f, 8.0f, 30.0f - static_cast<float>(i)},
            glm::vec3{0.0f, 0.0f, -1.0f},
            glm::vec3{0.0f, 1.0f, 0.0f});
        engine.set_node_volume(beacon->id, 0.75f);
    }
    g_track_allocs.store(false, std::memory_order_relaxed);
    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);

    // Remove node + prune releases slot cleanly
    IRIGE_CHECK(scene.remove_node(amb_id));
    engine.prune_missing_nodes(scene);
    IRIGE_CHECK(engine.loaded_source_count() == 1u);

    engine.stop_all();
    IRIGE_CHECK(engine.playing_source_count() == 0u);
    engine.shutdown();
    IRIGE_CHECK(!engine.is_initialized());

    std::cout << "[PASS] test_audio_engine_null_backend\n";
    return 0;
}

int test_skeletal_animation_cpu(const std::filesystem::path& project_root) {
    irige::assets::Skeleton skel;
    std::string err;
    IRIGE_CHECK(irige::assets::GltfImporter::load_skeleton_only(
        project_root / "assets" / "models" / "sample_character.glb", skel, err));
    IRIGE_CHECK(!skel.empty());
    IRIGE_CHECK(skel.bone_count() == 8u);
    IRIGE_CHECK(skel.find_joint("Root") == 0);
    IRIGE_CHECK(skel.find_joint("Pelvis") >= 0);
    IRIGE_CHECK(skel.find_joint("Spine") >= 0);
    IRIGE_CHECK(skel.find_joint("Head") >= 0);
    IRIGE_CHECK(skel.find_joint("LeftArm") >= 0);
    IRIGE_CHECK(skel.find_joint("RightArm") >= 0);
    IRIGE_CHECK(skel.find_joint("LeftLeg") >= 0);
    IRIGE_CHECK(skel.find_joint("RightLeg") >= 0);

    // Topological parent-before-child ordering guarantee
    for (std::size_t i = 0; i < skel.joints.size(); ++i) {
        IRIGE_CHECK(skel.joints[i].parent_index < static_cast<int>(i));
    }

    IRIGE_CHECK(skel.clips.size() == 2u);
    IRIGE_CHECK(std::string_view(skel.clips[0].name) == "Idle");
    IRIGE_CHECK(std::string_view(skel.clips[1].name) == "Run");
    IRIGE_CHECK(skel.clips[0].duration >= 1.5f);
    IRIGE_CHECK(skel.clips[1].duration >= 0.5f);

    irige::animation::AnimationPlayer player;
    player.reset_to_bind(&skel);
    IRIGE_CHECK(player.active_bone_count() == 8u);
    for (const glm::mat4& m : player.skin_matrices()) {
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) {
                IRIGE_CHECK(std::isfinite(m[c][r]));
            }
        }
    }

    player.play_clip(0, true);
    player.set_time(&skel, 0.0f);
    const int left_arm_idx = skel.find_joint("LeftArm");
    IRIGE_CHECK(left_arm_idx >= 0);
    const glm::mat4 idle_arm_t0 = player.skin_matrices()[static_cast<std::size_t>(left_arm_idx)];

    player.set_time(&skel, 0.6f);
    const glm::mat4 idle_arm_t6 = player.skin_matrices()[static_cast<std::size_t>(left_arm_idx)];
    float idle_diff = 0.0f;
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            idle_diff += std::abs(idle_arm_t6[c][r] - idle_arm_t0[c][r]);
        }
    }
    IRIGE_CHECK(idle_diff > 1e-3f);

    // Crossfade blending + strict zero-allocation check inside step() & evaluate_pose()
    player.crossfade_to(1, 0.4f);
    player.set_playing(true);

    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    player.step(&skel, 0.1f);
    IRIGE_CHECK(player.is_blending());
    IRIGE_CHECK(player.previous_clip() == 0);
    IRIGE_CHECK(player.current_clip() == 1);
    IRIGE_CHECK(player.blend_alpha() > 0.15f && player.blend_alpha() < 0.85f);
    player.step(&skel, 0.4f);
    g_track_allocs.store(false, std::memory_order_relaxed);
    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
    IRIGE_CHECK(!player.is_blending());

    // Shortest-path SLERP check across antipodal negative-dot quaternions
    {
        irige::assets::Skeleton slerp_skel;
        irige::assets::BoneJoint j{};
        irige::assets::Skeleton::copy_label(j.name, "Root");
        slerp_skel.joints.push_back(j);

        irige::assets::AnimationClip c{};
        irige::assets::Skeleton::copy_label(c.name, "AntipodalSlerp");
        c.duration = 1.0f;
        irige::assets::JointChannel ch{};
        const glm::quat q0{1.0f, 0.0f, 0.0f, 0.0f};
        const glm::quat q1_neg = glm::normalize(glm::quat{-std::cos(0.1f), 0.0f, std::sin(0.1f), 0.0f});
        ch.rotation_keys = {{0.0f, q0}, {1.0f, q1_neg}};
        c.channels.push_back(ch);
        slerp_skel.clips.push_back(c);

        irige::animation::AnimationPlayer sp;
        sp.reset_to_bind(&slerp_skel);
        sp.play_clip(0, true);
        sp.set_time(&slerp_skel, 0.5f);
        const glm::mat4 m = sp.skin_matrices()[0];
        IRIGE_CHECK(m[2][2] > 0.98f);
    }

    std::cout << "[PASS] test_skeletal_animation_cpu\n";
    return 0;
}

int test_engine_runtime_headless(
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& project_root) {
    irige::assets::Skeleton char_skel;
    std::string skel_err;
    IRIGE_CHECK(irige::assets::GltfImporter::load_skeleton_only(
        project_root / "assets" / "models" / "sample_character.glb", char_skel, skel_err));

    irige::runtime::EngineRuntime rt;
    irige::editor::ConsoleLog console;
    irige::runtime::RuntimeHooks hooks{};
    hooks.user_data = &console;
    hooks.render_user_data = &char_skel;
    hooks.force_null_audio = true;
    hooks.log = [](void* user, IrigeLogLevel level, const char* msg) noexcept {
        if (auto* log = static_cast<irige::editor::ConsoleLog*>(user); log && msg) {
            log->push(level, 0.0, msg, false);
        }
    };
    hooks.lookup_node_skeleton = [](void* user, const irige::scene::SceneNode& node) noexcept
        -> const irige::assets::Skeleton* {
        if (std::string_view(node.asset_path) == "assets/models/sample_character.glb") {
            return static_cast<const irige::assets::Skeleton*>(user);
        }
        return nullptr;
    };
    IRIGE_CHECK(rt.init(exe_dir, project_root, project_root, irige::rhi::QualityPreset::Low, hooks));
    rt.setup_starter_scene();
    IRIGE_CHECK(irige_ecs_count(rt.ecs_world()) == 10000u);
    IRIGE_CHECK(rt.simulation_state() == irige::runtime::SimulationState::Stopped);
    IRIGE_CHECK(rt.audio_engine().is_initialized());
    IRIGE_CHECK(rt.audio_engine().is_null_backend());
    IRIGE_CHECK(rt.audio_engine().is_node_loaded(rt.scene().beacon_audio_node_id()));
    IRIGE_CHECK(!rt.audio_engine().is_node_playing(rt.scene().beacon_audio_node_id()));

    const glm::vec3 player_before = rt.scene().find_node(rt.scene().player_node_id())->transform.position;
    const float sun_before = rt.scene().sun().azimuth_rad;

    irige::core::FrameTimer timer(1.0 / 60.0);
    irige::core::FrameProfiler profiler;
    irige::runtime::RuntimeControlInput ctrl{};

    // Stopped steady-state step: zero C++ allocations
    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    for (int i = 0; i < 4; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(18));
        timer.tick();
        profiler.begin_frame();
        rt.step(timer, ctrl, &profiler);
        profiler.end_frame();
    }
    g_track_allocs.store(false, std::memory_order_relaxed);
    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);

    // Enter Play mode headless, sprint forward, verify physics + ECS + Audio + scripts + profiler + zero allocs
    rt.enter_play_mode();
    IRIGE_CHECK(rt.simulation_state() == irige::runtime::SimulationState::Playing);
    IRIGE_CHECK(rt.is_follow_camera_active());
    IRIGE_CHECK(rt.audio_engine().is_node_playing(rt.scene().beacon_audio_node_id()));
    rt.set_character_test_input(1.0f, 0.0f, true, false);

    // Warm 1 step, then track 6 steps
    std::this_thread::sleep_for(std::chrono::milliseconds(18));
    timer.tick();
    rt.step(timer, ctrl, &profiler);

    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    for (int i = 0; i < 6; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(18));
        timer.tick();
        profiler.begin_frame();
        rt.step(timer, ctrl, &profiler);
        profiler.end_frame();
    }
    g_track_allocs.store(false, std::memory_order_relaxed);
    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
    IRIGE_CHECK(profiler.stats(irige::core::ProfilePass::EcsStep).smoothed_ms > 0.0);
    IRIGE_CHECK(profiler.stats(irige::core::ProfilePass::Physics).smoothed_ms > 0.0);
    IRIGE_CHECK(profiler.stats(irige::core::ProfilePass::Audio).smoothed_ms > 0.0);
    IRIGE_CHECK(profiler.stats(irige::core::ProfilePass::Animation).raw_ms >= 0.0);

    const auto* player_mid_node = rt.scene().find_node(rt.scene().player_node_id());
    IRIGE_CHECK(player_mid_node != nullptr);
    IRIGE_CHECK(player_mid_node->animation.clip_index == 1);  // Auto-blended Idle -> Run
    const auto* player_anim = rt.find_animation_player(rt.scene().player_node_id());
    IRIGE_CHECK(player_anim != nullptr && player_anim->active_bone_count() == 8u);
    IRIGE_CHECK(player_anim->current_clip() == 1);

    // Stopping input decelerates below 0.35 m/s and auto-blends Run -> Idle
    rt.set_character_test_input(0.0f, 0.0f, false, false);
    for (int i = 0; i < 30; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(18));
        timer.tick();
        rt.step(timer, ctrl, &profiler);
    }
    IRIGE_CHECK(rt.scene().find_node(rt.scene().player_node_id())->animation.clip_index == 0);

    const glm::vec3 player_mid = rt.scene().find_node(rt.scene().player_node_id())->transform.position;
    IRIGE_CHECK(player_mid.z < player_before.z - 0.1f);
    IRIGE_CHECK(std::abs(rt.scene().sun().azimuth_rad - sun_before) > 0.01f);

    // Pause & Stop lifecycle stops/pauses audio and restores pre-Play volume/transforms
    rt.toggle_pause_mode();
    IRIGE_CHECK(rt.simulation_state() == irige::runtime::SimulationState::Paused);
    IRIGE_CHECK(!rt.audio_engine().is_node_playing(rt.scene().beacon_audio_node_id()));
    rt.stop_play_mode();
    IRIGE_CHECK(rt.simulation_state() == irige::runtime::SimulationState::Stopped);
    IRIGE_CHECK(!rt.audio_engine().is_node_playing(rt.scene().beacon_audio_node_id()));
    IRIGE_CHECK(glm::length(rt.scene().find_node(rt.scene().player_node_id())->transform.position - player_before) < 1e-4f);
    IRIGE_CHECK(std::abs(rt.scene().sun().azimuth_rad - sun_before) < 1e-4f);

    // Stage 8: Verify native script play_audio_node / set_audio_volume / stop_audio_node via IrigeEngineAPI
    {
        const auto script_audio_id = rt.scene().add_node(
            "ScriptAudio", irige::scene::NodeType::AudioSource3D, rt.scene().root_id());
        IRIGE_CHECK(script_audio_id != irige::scene::kInvalidNodeId);
        auto* script_audio = rt.scene().find_node(script_audio_id);
        IRIGE_CHECK(script_audio != nullptr);
        irige::scene::Scene::set_node_audio(*script_audio, "assets/audio/ambient_pad.wav");
        script_audio->audio.looping = true;
        script_audio->audio.autoplay = false;
        script_audio->audio.volume = 1.0f;
        IRIGE_CHECK(rt.sync_audio_source(*script_audio));

        irige::scene::Scene::set_node_script(*script_audio, "fixtures/irige_audio_script_fixture");
        IRIGE_CHECK(rt.script_host().sync_node(
            script_audio->id, script_audio->script_path, true, false, true));

        rt.enter_play_mode();
        IRIGE_CHECK(rt.audio_engine().is_node_playing(script_audio_id));
        IRIGE_CHECK(std::abs(script_audio->audio.volume - 0.42f) < 1e-5f);

        rt.stop_play_mode();
        IRIGE_CHECK(!rt.audio_engine().is_node_playing(script_audio_id));
        IRIGE_CHECK(std::abs(script_audio->audio.volume - 1.0f) < 1e-5f);

        rt.script_host().unload_node(script_audio_id);
        rt.scene().remove_node(script_audio_id);
        rt.audio_engine().prune_missing_nodes(rt.scene());
    }

    // Stage 9: Verify native script play_animation via IrigeEngineAPI
    {
        const auto anim_prop_id = rt.scene().add_node(
            "AnimatedProp", irige::scene::NodeType::MeshInstance, rt.scene().root_id());
        IRIGE_CHECK(anim_prop_id != irige::scene::kInvalidNodeId);
        auto* anim_prop = rt.scene().find_node(anim_prop_id);
        IRIGE_CHECK(anim_prop != nullptr);
        irige::scene::Scene::set_node_asset(*anim_prop, "assets/models/sample_character.glb");
        anim_prop->animation.clip_index = 0;
        anim_prop->animation.playing = true;
        rt.sync_node_animation(*anim_prop);

        irige::scene::Scene::set_node_script(*anim_prop, "fixtures/irige_anim_script_fixture");
        IRIGE_CHECK(rt.script_host().sync_node(
            anim_prop->id, anim_prop->script_path, true, false, true));

        rt.enter_play_mode();
        const auto* prop_player = rt.find_animation_player(anim_prop_id);
        IRIGE_CHECK(prop_player != nullptr);
        IRIGE_CHECK(prop_player->current_clip() == 1);
        IRIGE_CHECK(prop_player->is_blending());
        IRIGE_CHECK(anim_prop->animation.clip_index == 1);

        rt.stop_play_mode();
        IRIGE_CHECK(anim_prop->animation.clip_index == 0);

        rt.script_host().unload_node(anim_prop_id);
        rt.scene().remove_node(anim_prop_id);
        rt.sync_all_animations(false);
    }

    rt.shutdown();
    std::cout << "[PASS] test_engine_runtime_headless\n";
    return 0;
}

int test_undo_stack_unit() {
    auto scene = std::make_unique<irige::scene::Scene>();
    irige::scene::Camera cam;
    scene->sync_to_camera(cam);

    irige::editor::UndoStack stack;
    IRIGE_CHECK(!stack.can_undo());
    IRIGE_CHECK(!stack.can_redo());
    IRIGE_CHECK(stack.undo_count() == 0u);

    const auto pillar_id = scene->sample_pillar_node_id();
    const float base_x = scene->find_node(pillar_id)->transform.position.x;
    irige::scene::NodeId sel = pillar_id;
    std::uint32_t counter = 1u;

    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);

    stack.reset_from_scene(*scene, cam, sel, counter);
    IRIGE_CHECK(!stack.can_undo());

    // Push 3 distinct actions
    scene->find_node(pillar_id)->transform.position.x = 10.0f;
    stack.push_from_scene(*scene, cam, sel, counter, "Move 10");

    const auto added_id = scene->add_node("PropA", irige::scene::NodeType::Empty, scene->root_id());
    ++counter;
    sel = added_id;
    stack.push_from_scene(*scene, cam, sel, counter, "Add PropA");

    scene->find_node(pillar_id)->transform.position.x = 25.0f;
    sel = pillar_id;
    stack.push_from_scene(*scene, cam, sel, counter, "Move 25");

    IRIGE_CHECK(stack.undo_count() == 3u);
    IRIGE_CHECK(std::string_view(stack.undo_label()) == "Move 25");

    // Multi-step undo + redo
    IRIGE_CHECK(stack.undo(*scene, cam, sel, counter) != nullptr);
    IRIGE_CHECK(std::abs(scene->find_node(pillar_id)->transform.position.x - 10.0f) < 1e-5f);
    IRIGE_CHECK(sel == added_id);
    IRIGE_CHECK(std::string_view(stack.redo_label()) == "Move 25");

    IRIGE_CHECK(stack.undo(*scene, cam, sel, counter) != nullptr);
    IRIGE_CHECK(scene->find_node(added_id) == nullptr);
    IRIGE_CHECK(stack.undo_count() == 1u);
    IRIGE_CHECK(stack.redo_count() == 2u);

    IRIGE_CHECK(stack.redo(*scene, cam, sel, counter) != nullptr);
    IRIGE_CHECK(scene->find_node(added_id) != nullptr);
    IRIGE_CHECK(stack.redo_count() == 1u);

    // Pushing after an undo clears the redo tail cleanly
    scene->find_node(pillar_id)->transform.position.x = 42.0f;
    stack.push_from_scene(*scene, cam, sel, counter, "Branch 42");
    IRIGE_CHECK(!stack.can_redo());
    IRIGE_CHECK(stack.redo_count() == 0u);
    IRIGE_CHECK(std::string_view(stack.undo_label()) == "Branch 42");

    // Ring-buffer wrap-around beyond kMaxUndoEntries (64)
    scene->reset_default();
    sel = pillar_id;
    counter = 1u;
    scene->find_node(pillar_id)->transform.position.x = base_x;
    stack.reset_from_scene(*scene, cam, sel, counter);

    for (std::size_t step = 1u; step <= 75u; ++step) {
        scene->find_node(pillar_id)->transform.position.x = static_cast<float>(step);
        stack.push_from_scene(*scene, cam, sel, counter, "WrapStep");
    }
    IRIGE_CHECK(stack.undo_count() == irige::editor::UndoStack::kMaxUndoEntries);

    for (std::size_t u = 0u; u < irige::editor::UndoStack::kMaxUndoEntries; ++u) {
        IRIGE_CHECK(stack.undo(*scene, cam, sel, counter) != nullptr);
    }
    IRIGE_CHECK(!stack.can_undo());
    IRIGE_CHECK(std::abs(scene->find_node(pillar_id)->transform.position.x - 11.0f) < 1e-4f);

    for (std::size_t r = 0u; r < irige::editor::UndoStack::kMaxUndoEntries; ++r) {
        IRIGE_CHECK(stack.redo(*scene, cam, sel, counter) != nullptr);
    }
    IRIGE_CHECK(!stack.can_redo());
    IRIGE_CHECK(std::abs(scene->find_node(pillar_id)->transform.position.x - 75.0f) < 1e-4f);

    g_track_allocs.store(false, std::memory_order_relaxed);
    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);

    std::cout << "[PASS] test_undo_stack_unit\n";
    return 0;
}

int test_game_exporter_and_standalone_runtime(
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& project_root) {
    namespace fs = std::filesystem;
    std::error_code ec;

    const fs::path export_dir = fs::temp_directory_path(ec) / "irige_stage10_export_test";
    fs::remove_all(export_dir, ec);

    irige::editor::ExportRequest req{};
    req.project = irige::scene::starter_project_manifest(project_root);
    req.output_dir = export_dir;
    req.exe_dir = exe_dir;
    req.engine_root = project_root;

    const irige::editor::ExportResult res = irige::editor::GameExporter::export_project(req);
    IRIGE_CHECK(res.success);
    IRIGE_CHECK(res.files_copied >= 8u);
    IRIGE_CHECK(res.total_bytes > 0u);
    IRIGE_CHECK(fs::exists(res.runtime_binary, ec));
    IRIGE_CHECK(fs::exists(export_dir / "project.irige", ec));
    IRIGE_CHECK(fs::is_directory(export_dir / "shaders", ec));
    IRIGE_CHECK(fs::exists(export_dir / "shaders" / "pbr_skinned.vert", ec));
    IRIGE_CHECK(fs::exists(export_dir / "assets" / "models" / "sample_character.glb", ec));
    IRIGE_CHECK(fs::exists(export_dir / "assets" / "models" / "sample_pillar.glb", ec));
    IRIGE_CHECK(fs::exists(export_dir / "assets" / "scenes" / "default.irige", ec));
    IRIGE_CHECK(fs::exists(export_dir / "assets" / "audio" / "beacon_chime.wav", ec));
    IRIGE_CHECK(fs::is_directory(export_dir / "scripts", ec));

    // Verify the exported standalone executable actually boots and runs 5 frames cleanly with exit code 0
#if defined(_WIN32)
    const std::string cmd =
        "cd /d \"" + export_dir.string() + "\" && \"" + res.runtime_binary.string() +
        "\" --max-frames 5 --null-audio";
#else
    const std::string cmd =
        "cd \"" + export_dir.string() + "\" && \"./" + res.runtime_binary.filename().string() +
        "\" --max-frames 5 --null-audio";
#endif
    const int exit_code = std::system(cmd.c_str());
    IRIGE_CHECK(exit_code == 0);

#if defined(_WIN32)
    const std::string low_cmd =
        "cd /d \"" + export_dir.string() + "\" && \"" + res.runtime_binary.string() +
        "\" --quality low --max-frames 3 --null-audio";
    const std::string ultra_cmd =
        "cd /d \"" + export_dir.string() + "\" && \"" + res.runtime_binary.string() +
        "\" --quality ultra --max-frames 3 --null-audio";
#else
    const std::string low_cmd =
        "cd \"" + export_dir.string() + "\" && \"./" + res.runtime_binary.filename().string() +
        "\" --quality low --max-frames 3 --null-audio";
    const std::string ultra_cmd =
        "cd \"" + export_dir.string() + "\" && \"./" + res.runtime_binary.filename().string() +
        "\" --quality ultra --max-frames 3 --null-audio";
#endif
    IRIGE_CHECK(std::system(low_cmd.c_str()) == 0);
    IRIGE_CHECK(std::system(ultra_cmd.c_str()) == 0);

    // Invalid empty destination fails cleanly
    irige::editor::ExportRequest bad_req = req;
    bad_req.output_dir.clear();
    const auto bad_res = irige::editor::GameExporter::export_project(bad_req);
    IRIGE_CHECK(!bad_res.success);
    IRIGE_CHECK(!bad_res.error_message.empty());

    fs::remove_all(export_dir, ec);
    std::cout << "[PASS] test_game_exporter_and_standalone_runtime\n";
    return 0;
}

int test_two_phase_gltf_cpu_decode(const std::filesystem::path& project_root) {
    namespace fs = std::filesystem;
    std::error_code ec;

    irige::assets::CpuMeshModel pillar_cpu;
    irige::assets::CpuMeshModel char_cpu;
    std::string pillar_err;
    std::string char_err;
    bool pillar_ok = false;
    bool char_ok = false;

    // Run Phase 1 CPU decode strictly on a non-GL background thread
    std::thread worker([&]() {
        pillar_ok = irige::assets::GltfImporter::load_cpu_model(
            project_root / "assets" / "models" / "sample_pillar.glb", pillar_cpu, pillar_err);
        char_ok = irige::assets::GltfImporter::load_cpu_model(
            project_root / "assets" / "models" / "sample_character.glb", char_cpu, char_err);
    });
    worker.join();

    IRIGE_CHECK(pillar_ok);
    IRIGE_CHECK(pillar_cpu.is_valid());
    IRIGE_CHECK(!pillar_cpu.has_skin);
    IRIGE_CHECK(pillar_cpu.total_triangles == 32u);
    IRIGE_CHECK(pillar_cpu.textures.size() == 3u);
    IRIGE_CHECK(pillar_cpu.textures[0].width == 64 && pillar_cpu.textures[0].height == 64);
    IRIGE_CHECK(pillar_cpu.textures[0].rgba_pixels.size() == 64u * 64u * 4u);

    IRIGE_CHECK(char_ok);
    IRIGE_CHECK(char_cpu.is_valid());
    IRIGE_CHECK(char_cpu.is_skinned());
    IRIGE_CHECK(char_cpu.total_triangles == 108u);
    IRIGE_CHECK(char_cpu.skeleton.bone_count() == 8u);
    IRIGE_CHECK(char_cpu.skeleton.clips.size() == 2u);
    IRIGE_CHECK(char_cpu.textures.size() == 1u);

    // Optional max-dimension downscale according to texture budget
    irige::assets::CpuMeshModel downscaled_cpu;
    std::string ds_err;
    IRIGE_CHECK(irige::assets::GltfImporter::load_cpu_model(
        project_root / "assets" / "models" / "sample_pillar.glb", downscaled_cpu, ds_err, 16));
    IRIGE_CHECK(downscaled_cpu.textures.size() == 3u);
    for (const auto& tex : downscaled_cpu.textures) {
        IRIGE_CHECK(tex.width == 16 && tex.height == 16);
        IRIGE_CHECK(tex.rgba_pixels.size() == 16u * 16u * 4u);
    }

    // Missing / corrupt failure handling
    irige::assets::CpuMeshModel bad_cpu;
    IRIGE_CHECK(!irige::assets::GltfImporter::load_cpu_model(
        project_root / "assets" / "models" / "nonexistent_cpu_test.glb", bad_cpu, ds_err));
    IRIGE_CHECK(!ds_err.empty());

    const fs::path corrupt_cpu = fs::temp_directory_path(ec) / "irige_cpu_corrupt.glb";
    {
        std::ofstream ofs(corrupt_cpu, std::ios::binary);
        ofs << "corrupt_glb_data";
    }
    IRIGE_CHECK(!irige::assets::GltfImporter::load_cpu_model(corrupt_cpu, bad_cpu, ds_err));
    fs::remove(corrupt_cpu, ec);

    std::cout << "[PASS] test_two_phase_gltf_cpu_decode\n";
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path exe_dir = (argc > 0 && argv && argv[0])
        ? fs::absolute(fs::path(argv[0]), ec).parent_path()
        : fs::current_path(ec);
    fs::path project_root = fs::current_path(ec);
    if (!fs::exists(project_root / "CMakeLists.txt", ec)) {
        project_root = exe_dir.parent_path();
    }

    if (test_arena_and_console() != 0) return 1;
    if (test_frame_profiler_and_heightmap_ffi() != 0) return 1;
    if (test_scene_hierarchy_and_terrain_clamping() != 0) return 1;
    if (test_undo_stack_unit() != 0) return 1;
    if (test_native_script_host_and_hot_reload(exe_dir) != 0) return 1;
    if (test_ecs_10k_cull_and_pack() != 0) return 1;
    if (test_scene_serialization(project_root) != 0) return 1;
    if (test_viewport_picking() != 0) return 1;
    if (test_project_manager(project_root) != 0) return 1;
    if (test_physics_spatial_hash_and_character() != 0) return 1;
    if (test_audio_engine_null_backend(project_root) != 0) return 1;
    if (test_skeletal_animation_cpu(project_root) != 0) return 1;
    if (test_two_phase_gltf_cpu_decode(project_root) != 0) return 1;
    if (test_engine_runtime_headless(exe_dir, project_root) != 0) return 1;
    if (test_game_exporter_and_standalone_runtime(exe_dir, project_root) != 0) return 1;
    if (test_rhi_fbo_and_editor(exe_dir, project_root) != 0) return 1;

    std::cout << "ALL STAGE 11 TESTS PASSED\n";
    return 0;
}
