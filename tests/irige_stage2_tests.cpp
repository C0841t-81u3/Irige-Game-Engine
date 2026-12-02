#include <cassert>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>

#include "core/arena.hpp"
#include "core/timer.hpp"
#include "editor/console_log.hpp"
#include "editor/editor_app.hpp"
#include "irige/c_api.h"
#include "irige/script_api.h"
#include "rhi/framebuffer.hpp"
#include "rhi/gl_loader.hpp"
#include "rhi/renderer.hpp"
#include "scene/camera.hpp"
#include "scene/scene.hpp"
#include "scripting/native_script_host.hpp"
#include "world/terrain.hpp"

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
    }
}

int test_arena() {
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

    std::cout << "[PASS] test_arena\n";
    return 0;
}

int test_scene_hierarchy() {
    irige::scene::Scene scene;
    irige::scene::Camera cam;
    scene.sync_to_camera(cam);

    IRIGE_CHECK(scene.node_count() == 4);
    IRIGE_CHECK(scene.find_node_by_name("Root") != nullptr);
    IRIGE_CHECK(scene.find_node_by_name("MainCamera") != nullptr);
    IRIGE_CHECK(scene.find_node_by_name("SunLight") != nullptr);
    IRIGE_CHECK(scene.find_node_by_name("Terrain") != nullptr);

    // Core nodes cannot be removed
    IRIGE_CHECK(!scene.remove_node(scene.root_id()));
    IRIGE_CHECK(!scene.remove_node(scene.camera_node_id()));
    IRIGE_CHECK(!scene.remove_node(scene.sun_node_id()));
    IRIGE_CHECK(!scene.remove_node(scene.terrain_node_id()));
    IRIGE_CHECK(scene.node_count() == 4);

    // Subtree insertion & recursive deletion
    const auto parent = scene.add_node("PropGroup", irige::scene::NodeType::Empty, scene.root_id());
    const auto child = scene.add_node("PropChild", irige::scene::NodeType::Empty, parent);
    IRIGE_CHECK(parent != irige::scene::kInvalidNodeId);
    IRIGE_CHECK(child != irige::scene::kInvalidNodeId);
    IRIGE_CHECK(scene.node_count() == 6);

    IRIGE_CHECK(scene.remove_node(parent));
    IRIGE_CHECK(scene.node_count() == 4);
    IRIGE_CHECK(scene.find_node(parent) == nullptr);
    IRIGE_CHECK(scene.find_node(child) == nullptr);

    // Snapshot capture and restore
    const auto snap = scene.capture_snapshot(cam);
    cam.position.y += 25.0f;
    cam.fov_deg = 78.0f;
    scene.sun().azimuth_rad = 2.4f;
    scene.sync_from_camera(cam);
    scene.restore_snapshot(snap, cam);
    IRIGE_CHECK(std::abs(cam.position.y - 38.0f) < 1e-4f);
    IRIGE_CHECK(std::abs(cam.fov_deg - 55.0f) < 1e-4f);
    IRIGE_CHECK(std::abs(scene.sun().azimuth_rad - 0.55f) < 1e-4f);

    std::cout << "[PASS] test_scene_hierarchy\n";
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
    };

    irige::scripting::NativeScriptHost host;
    host.init(api, exe_dir);

    auto* sun = scene.find_node(scene.sun_node_id());
    auto* cam_node = scene.find_node(scene.camera_node_id());
    IRIGE_CHECK(sun != nullptr && cam_node != nullptr);

    irige::scene::Scene::set_node_script(*sun, "scripts/rust_day_cycle");
    irige::scene::Scene::set_node_script(*cam_node, "scripts/cpp_camera_bob");

    IRIGE_CHECK(host.sync_node(sun->id, sun->script_path, true, false));
    IRIGE_CHECK(host.sync_node(cam_node->id, cam_node->script_path, true, false));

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

    // Pause blocks on_update ticks
    host.pause_all();
    IRIGE_CHECK(host.query_slot(sun->id).status == irige::scripting::ScriptStatus::Paused);
    host.update_all(0.5f);
    IRIGE_CHECK(std::abs(scene.sun().azimuth_rad - sun_after_play) < 1e-6f);
    IRIGE_CHECK(std::abs(cam.position.y - cam_y_after_play) < 1e-6f);

    // Resume continues ticking
    host.resume_all();
    host.update_all(0.1f);
    IRIGE_CHECK(std::abs(scene.sun().azimuth_rad - sun_after_play) > 0.01f);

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
    IRIGE_CHECK(host.sync_node(temp_node, hot_node->script_path, true, true));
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

    // Error edge cases: missing file, empty file, empty path
    const auto err_node = scene.add_node("ErrNode", irige::scene::NodeType::Empty, scene.root_id());
    IRIGE_CHECK(!host.sync_node(err_node, "/nonexistent/irige/missing_script.so", true, false));
    IRIGE_CHECK(host.query_slot(err_node).status == irige::scripting::ScriptStatus::Error);

    const fs::path empty_file = hot_dir / "empty_bad.so";
    {
        std::ofstream ofs(empty_file, std::ios::binary);
    }
    IRIGE_CHECK(!host.sync_node(err_node, empty_file.string(), true, false));
    IRIGE_CHECK(host.query_slot(err_node).status == irige::scripting::ScriptStatus::Error);

    IRIGE_CHECK(host.sync_node(err_node, "", true, false));
    IRIGE_CHECK(host.query_slot(err_node).status == irige::scripting::ScriptStatus::Unloaded);

    host.stop_all();
    host.shutdown();
    fs::remove_all(hot_dir, ec);

    std::cout << "[PASS] test_native_script_host_and_hot_reload\n";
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

    GLFWwindow* window = glfwCreateWindow(640, 480, "Irige Test Window", nullptr, nullptr);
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

    fbo.destroy();

    // Full EditorApp integration test across multiple frames
    irige::core::LinearArena arena(4u * 1024u * 1024u);
    irige::core::FrameTimer timer(1.0 / 60.0);
    irige::editor::EditorApp editor;
    IRIGE_CHECK(editor.init(window, renderer.get(), irige::rhi::QualityPreset::Low, exe_dir, project_root));
    IRIGE_CHECK(editor.scene().node_count() == 4);
    IRIGE_CHECK(editor.console().count() >= 3);
    for (int i = 0; i < 6; ++i) {
        editor.tick_and_render(arena, timer);
    }
    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);
    editor.shutdown();

    renderer.reset();
    glfwDestroyWindow(window);
    glfwTerminate();

    std::cout << "[PASS] test_rhi_fbo_and_editor\n";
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

    if (test_arena() != 0) return 1;
    if (test_scene_hierarchy() != 0) return 1;
    if (test_native_script_host_and_hot_reload(exe_dir) != 0) return 1;
    if (test_rhi_fbo_and_editor(exe_dir, project_root) != 0) return 1;

    std::cout << "ALL STAGE 2 TESTS PASSED\n";
    return 0;
}
