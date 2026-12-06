#include "tests/test_harness.hpp"

#include <cmath>
#include <fstream>
#include <string>

#include "editor/console_log.hpp"
#include "editor/project_manager.hpp"
#include "editor/undo_stack.hpp"
#include "irige/script_api.h"
#include "scene/camera.hpp"
#include "scene/scene.hpp"
#include "scene/scene_serializer.hpp"
#include "scripting/native_script_host.hpp"

namespace irige::tests {

namespace {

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

}  // namespace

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

    sun->active = false;
    host.set_node_active(sun->id, false, true, false);
    host.update_all(0.5f);
    IRIGE_CHECK(std::abs(scene.sun().azimuth_rad - sun_after_play) < 1e-6f);
    host.reload_all(scene, true, false);
    IRIGE_CHECK(host.query_slot(sun->id).status == irige::scripting::ScriptStatus::Loaded);
    host.update_all(0.5f);
    IRIGE_CHECK(std::abs(scene.sun().azimuth_rad - sun_after_play) < 1e-6f);

    sun->active = true;
    host.set_node_active(sun->id, true, true, false);
    IRIGE_CHECK(host.query_slot(sun->id).status == irige::scripting::ScriptStatus::Running);
    host.update_all(0.1f);
    IRIGE_CHECK(std::abs(scene.sun().azimuth_rad - sun_after_play) > 0.01f);

    const float sun_before_pause = scene.sun().azimuth_rad;
    const float cam_before_pause = cam.position.y;
    host.pause_all();
    IRIGE_CHECK(host.query_slot(sun->id).status == irige::scripting::ScriptStatus::Paused);
    host.update_all(0.5f);
    IRIGE_CHECK(std::abs(scene.sun().azimuth_rad - sun_before_pause) < 1e-6f);
    IRIGE_CHECK(std::abs(cam.position.y - cam_before_pause) < 1e-6f);

    host.resume_all();
    host.update_all(0.1f);
    IRIGE_CHECK(std::abs(scene.sun().azimuth_rad - sun_before_pause) > 0.01f);

    {
        irige::scripting::NativeScriptHost sibling;
        sibling.init(api, exe_dir);
        IRIGE_CHECK(sibling.sync_node(sun->id, sun->script_path, true, false, true));
        sibling.shutdown();
    }
    host.reload_all(scene, true, false);
    IRIGE_CHECK(host.query_slot(sun->id).status == irige::scripting::ScriptStatus::Running);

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

    IRIGE_CHECK(fs::copy_file(src_lib, hot_lib, fs::copy_options::overwrite_existing, ec));
    host.reload_all(scene, true, false);
    const auto gen_after = host.query_slot(temp_node).generation;
    IRIGE_CHECK(gen_after > gen_before);
    IRIGE_CHECK(host.query_slot(temp_node).status == irige::scripting::ScriptStatus::Running);

    IRIGE_CHECK(scene.remove_node(temp_node));
    host.prune_missing_nodes(scene);
    IRIGE_CHECK(host.query_slot(temp_node).status == irige::scripting::ScriptStatus::Unloaded);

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

    irige::editor::ProjectManager::add_recent(tmp_hist, reloaded);
    irige::editor::ProjectManager::add_recent(tmp_hist, irige::editor::ProjectManager::starter_project(project_root));
    irige::editor::ProjectManager::add_recent(tmp_hist, reloaded);
    const auto recents = irige::editor::ProjectManager::load_recent(tmp_hist);
    IRIGE_CHECK(recents.size() == 2u);
    IRIGE_CHECK(recents[0].name == "SampleStage5Game");

    irige::editor::ProjectManifest bad{};
    IRIGE_CHECK(!irige::editor::ProjectManager::load_manifest(tmp_proj / "missing_dir", bad, err));
    IRIGE_CHECK(!err.empty());

    fs::remove_all(tmp_proj, ec);
    fs::remove(tmp_hist, ec);
    std::cout << "[PASS] test_project_manager\n";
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

    scene->find_node(pillar_id)->transform.position.x = 42.0f;
    stack.push_from_scene(*scene, cam, sel, counter, "Branch 42");
    IRIGE_CHECK(!stack.can_redo());
    IRIGE_CHECK(stack.redo_count() == 0u);
    IRIGE_CHECK(std::string_view(stack.undo_label()) == "Branch 42");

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

}  // namespace irige::tests
