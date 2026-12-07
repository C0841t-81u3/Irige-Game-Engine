#include "tests/test_harness.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>

#include <glm/glm.hpp>
#include <imgui.h>

#include "core/arena.hpp"
#include "core/service_registry.hpp"
#include "core/timer.hpp"
#include "editor/blender_bridge_service.hpp"
#include "editor/console_log.hpp"
#include "editor/editor_app.hpp"
#include "editor/keymap.hpp"
#include "editor/project_manager.hpp"
#include "editor/undo_stack.hpp"
#include "rhi/gl_loader.hpp"
#include "runtime/engine_runtime.hpp"

namespace irige::tests {

namespace {

bool console_contains(const irige::editor::ConsoleLog& log, std::string_view needle) noexcept {
    const std::size_t n = log.count();
    for (std::size_t i = 0u; i < n; ++i) {
        if (std::string_view(log.at(i).message).find(needle) != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

bool write_text_file(const std::filesystem::path& path, std::string_view content) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        return false;
    }
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    ofs.flush();
    return ofs.good();
}

int check_editor_zero_allocs(
    irige::editor::EditorApp& editor,
    irige::core::LinearArena& arena,
    irige::core::FrameTimer& timer,
    int frames) {
    for (int i = 0; i < 4; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(18));
        editor.tick_and_render(arena, timer);
    }
    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_imgui_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    for (int i = 0; i < frames; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(18));
        editor.tick_and_render(arena, timer);
    }
    g_track_allocs.store(false, std::memory_order_relaxed);
    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0u);
    IRIGE_CHECK(g_imgui_allocs.load(std::memory_order_relaxed) == 0u);
    return 0;
}

}  // namespace

int test_blender_keymap_unit() {
    using namespace irige::editor;

    GizmoOperation op = GizmoOperation::Translate;
    GizmoAxisLock axis = GizmoAxisLock::None;
    bool inspector_open = true;

    auto dispatch = [&](EditorKeymap km, KeymapInputSnapshot in) {
        const KeymapAction act = resolve_keymap_action(km, in);
        (void)apply_keymap_gizmo_or_ui_action(act, op, axis, inspector_open);
        return act;
    };

    // Blender G/R/S + X/Y/Z axis-lock + Escape transitions
    {
        KeymapInputSnapshot in{};
        in.key_r = true;
        IRIGE_CHECK(dispatch(EditorKeymap::Blender, in) == KeymapAction::GizmoRotate);
        IRIGE_CHECK(op == GizmoOperation::Rotate && axis == GizmoAxisLock::None);

        in = {};
        in.key_x = true;
        dispatch(EditorKeymap::Blender, in);
        IRIGE_CHECK(axis == GizmoAxisLock::X);
        dispatch(EditorKeymap::Blender, in);
        IRIGE_CHECK(axis == GizmoAxisLock::None);

        in = {};
        in.key_y = true;
        dispatch(EditorKeymap::Blender, in);
        IRIGE_CHECK(axis == GizmoAxisLock::Y);

        in = {};
        in.key_s = true;
        dispatch(EditorKeymap::Blender, in);
        IRIGE_CHECK(op == GizmoOperation::Scale && axis == GizmoAxisLock::None);

        in = {};
        in.key_g = true;
        dispatch(EditorKeymap::Blender, in);
        IRIGE_CHECK(op == GizmoOperation::Translate);

        in = {};
        in.key_z = true;
        dispatch(EditorKeymap::Blender, in);
        IRIGE_CHECK(axis == GizmoAxisLock::Z);

        in = {};
        in.key_escape = true;
        dispatch(EditorKeymap::Blender, in);
        IRIGE_CHECK(axis == GizmoAxisLock::None);
    }

    // Inspector N toggle, Shift+A, Numpad 1/3/7/., Ctrl guard, and Standard mode
    {
        KeymapInputSnapshot in{};
        in.key_n = true;
        dispatch(EditorKeymap::Blender, in);
        IRIGE_CHECK(!inspector_open);
        dispatch(EditorKeymap::Blender, in);
        IRIGE_CHECK(inspector_open);

        in = {};
        in.shift = true;
        in.key_a = true;
        IRIGE_CHECK(resolve_keymap_action(EditorKeymap::Blender, in) == KeymapAction::OpenAddMenu);

        in = {};
        in.key_numpad_1 = true;
        IRIGE_CHECK(resolve_keymap_action(EditorKeymap::Blender, in) == KeymapAction::ViewFront);
        in = {};
        in.key_numpad_3 = true;
        IRIGE_CHECK(resolve_keymap_action(EditorKeymap::Blender, in) == KeymapAction::ViewRight);
        in = {};
        in.key_numpad_7 = true;
        IRIGE_CHECK(resolve_keymap_action(EditorKeymap::Blender, in) == KeymapAction::ViewTop);
        in = {};
        in.key_numpad_dot = true;
        IRIGE_CHECK(resolve_keymap_action(EditorKeymap::Blender, in) == KeymapAction::FrameSelected);

        in = {};
        in.ctrl = true;
        in.key_g = true;
        IRIGE_CHECK(resolve_keymap_action(EditorKeymap::Blender, in) == KeymapAction::None);

        in = {};
        in.key_e = true;
        IRIGE_CHECK(resolve_keymap_action(EditorKeymap::Standard, in) == KeymapAction::GizmoRotate);
        in = {};
        in.key_w = true;
        IRIGE_CHECK(resolve_keymap_action(EditorKeymap::Standard, in) == KeymapAction::GizmoTranslate);
    }

    // Orbit / Pan / Zoom / Numpad 1/3/7 camera math
    {
        irige::scene::Camera cam{};
        BlenderOrbitCamera orbit{};
        orbit.set_target(glm::vec3{0.0f, 12.0f, 24.0f}, 40.0f);
        orbit.apply_to_camera(cam);
        IRIGE_CHECK(std::abs(glm::length(cam.position - orbit.pivot) - 40.0f) < 1e-3f);

        const float yaw0 = cam.yaw_deg;
        const float pitch0 = cam.pitch_deg;
        orbit.orbit(cam, 120.0f, -60.0f);
        IRIGE_CHECK(std::abs(cam.yaw_deg - yaw0) > 10.0f && std::abs(cam.pitch_deg - pitch0) > 5.0f);
        IRIGE_CHECK(std::abs(glm::length(cam.position - orbit.pivot) - 40.0f) < 1e-3f);

        const glm::vec3 pivot0 = orbit.pivot;
        orbit.pan(cam, 50.0f, 25.0f);
        IRIGE_CHECK(glm::length(orbit.pivot - pivot0) > 0.5f);
        IRIGE_CHECK(std::abs(glm::length(cam.position - orbit.pivot) - 40.0f) < 1e-3f);

        const float dist0 = orbit.distance;
        orbit.zoom(cam, 3.0f);
        IRIGE_CHECK(orbit.distance < dist0 - 5.0f);
        IRIGE_CHECK(std::abs(glm::length(cam.position - orbit.pivot) - orbit.distance) < 1e-3f);

        orbit.snap_view(cam, BlenderViewPreset::Front);
        IRIGE_CHECK(std::abs(cam.yaw_deg - (-90.0f)) < 1e-4f && std::abs(cam.pitch_deg) < 1e-4f);
        IRIGE_CHECK(glm::length(cam.forward() - glm::vec3{0.0f, 0.0f, -1.0f}) < 1e-4f);

        orbit.snap_view(cam, BlenderViewPreset::Right);
        IRIGE_CHECK(std::abs(cam.yaw_deg - 180.0f) < 1e-4f && std::abs(cam.pitch_deg) < 1e-4f);
        IRIGE_CHECK(glm::length(cam.forward() - glm::vec3{-1.0f, 0.0f, 0.0f}) < 1e-4f);

        orbit.snap_view(cam, BlenderViewPreset::Top);
        IRIGE_CHECK(cam.pitch_deg <= -84.9f && cam.forward().y < -0.99f);
    }

    std::cout << "[PASS] test_blender_keymap_unit\n";
    return 0;
}

int test_blender_bridge_headless(
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& project_root) {
    namespace fs = std::filesystem;
    using namespace irige::editor;
    std::error_code ec;

    // 1. Manifest parsing & malformed resilience
    {
        BridgeSyncPacket pkt{};
        IRIGE_CHECK(BlenderBridgeService::parse_manifest(
            "# Blender sync\r\nseq=42\r\naction=sync_model\r\nnode_name=HeroMesh\r\n"
            "asset_path=assets/models/hero.glb\r\nposition=1.5, 2.5, -3.5\r\n"
            "rotation_deg=0.0, 90.0, 0.0\r\nscale=2.0, 2.0, 2.0\r\n",
            pkt));
        IRIGE_CHECK(pkt.seq == 42u && pkt.action == BridgeAction::SyncModel && pkt.node_count == 1u);
        IRIGE_CHECK(std::string_view(pkt.nodes[0].node_name) == "HeroMesh");
        IRIGE_CHECK(std::abs(pkt.nodes[0].position.x - 1.5f) < 1e-5f);
        IRIGE_CHECK(std::abs(pkt.nodes[0].rotation_deg.y - 90.0f) < 1e-5f);
        IRIGE_CHECK(std::abs(pkt.nodes[0].scale.z - 2.0f) < 1e-5f);

        IRIGE_CHECK(BlenderBridgeService::parse_manifest(
            "seq=43\naction=sync_scene\n[node]\nnode_name=MeshA\nasset_path=assets/models/a.glb\n"
            "[node]\nnode_name=MeshB\nasset_path=assets/models/b.glb\nscale=0,0,0\n",
            pkt));
        IRIGE_CHECK(pkt.seq == 43u && pkt.action == BridgeAction::SyncScene && pkt.node_count == 2u);
        IRIGE_CHECK(pkt.nodes[1].scale.x >= 0.01f);

        IRIGE_CHECK(!BlenderBridgeService::parse_manifest("", pkt));
        IRIGE_CHECK(!BlenderBridgeService::parse_manifest("seq=0\naction=sync_model\nnode_name=A\n", pkt));
        IRIGE_CHECK(!BlenderBridgeService::parse_manifest("seq=abc\naction=sync_model\nnode_name=A\n", pkt));
        IRIGE_CHECK(!BlenderBridgeService::parse_manifest("seq=1\naction=unknown\nnode_name=A\n", pkt));
        IRIGE_CHECK(!BlenderBridgeService::parse_manifest("seq=1\naction=sync_model\nnode_name=A\nposition=1,nan,3\n", pkt));
        IRIGE_CHECK(!BlenderBridgeService::parse_manifest("seq=1\naction=sync_model\nnode_name=A\nposition=1,2\n", pkt));
        IRIGE_CHECK(!BlenderBridgeService::parse_manifest("garbled_without_equals\n", pkt));
    }

    // 2. Live headless polling, UndoStack, sequence deduplication, and 0-alloc steady state
    const fs::path tmp_proj = fs::temp_directory_path(ec) / "irige_bridge_headless_test";
    fs::remove_all(tmp_proj, ec);
    IRIGE_CHECK(fs::create_directories(tmp_proj / "assets" / "models", ec));
    IRIGE_CHECK(fs::create_directories(tmp_proj / ".irige_bridge", ec));

    irige::runtime::EngineRuntime rt;
    ConsoleLog console;
    irige::runtime::RuntimeHooks hooks{};
    hooks.user_data = &console;
    hooks.force_null_audio = true;
    hooks.log = [](void* user, IrigeLogLevel level, const char* msg) noexcept {
        if (auto* log = static_cast<ConsoleLog*>(user); log && msg) {
            log->push(level, 0.0, msg, false);
        }
    };
    IRIGE_CHECK(rt.init(exe_dir, project_root, tmp_proj, irige::rhi::QualityPreset::Low, hooks));
    rt.setup_starter_scene();

    UndoStack undo_stack;
    struct BridgeTestActions {
        irige::runtime::EngineRuntime* rt{nullptr};
        UndoStack* undo{nullptr};
        irige::scene::NodeId* sel{nullptr};
        std::uint32_t* counter{nullptr};
        bool dirty{false};
    };
    EditorContext ctx{};
    BridgeTestActions act{&rt, &undo_stack, &ctx.selected_node_id, &ctx.added_node_counter, false};
    ctx.runtime = &rt;
    ctx.console = &console;
    ctx.selected_node_id = rt.scene().root_id();
    ctx.actions_user_data = &act;
    ctx.mark_scene_dirty_fn = [](void* u) noexcept { static_cast<BridgeTestActions*>(u)->dirty = true; };
    ctx.record_undo_fn = [](void* u, const char* label) noexcept {
        auto* a = static_cast<BridgeTestActions*>(u);
        a->undo->push_from_scene(a->rt->scene(), a->rt->camera(), *a->sel, *a->counter, label);
    };
    undo_stack.reset_from_scene(rt.scene(), rt.camera(), ctx.selected_node_id, ctx.added_node_counter);

    BlenderBridgeService bridge;
    bridge.configure(tmp_proj);
    bridge.register_service(rt.service_registry());
    IRIGE_CHECK(rt.service_registry().find_service(irige::core::EngineServiceId::BlenderBridge) != nullptr);

    auto check_headless_zero_alloc_poll = [&]() -> int {
        g_cpp_new_allocs.store(0, std::memory_order_relaxed);
        g_track_allocs.store(true, std::memory_order_relaxed);
        for (int i = 0; i < 10; ++i) {
            IRIGE_CHECK(!bridge.poll(0.26, ctx));
        }
        g_track_allocs.store(false, std::memory_order_relaxed);
        IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0u);
        return 0;
    };

    IRIGE_CHECK(check_headless_zero_alloc_poll() == 0);

    const fs::path manifest = bridge.manifest_path();
    IRIGE_CHECK(write_text_file(
        manifest,
        "seq=1\naction=sync_model\nnode_name=HeroMesh\nasset_path=assets/models/hero.glb\n"
        "position=4.0,10.0,-6.0\nrotation_deg=0.0,45.0,0.0\nscale=2.0,2.0,2.0\n"));
    IRIGE_CHECK(bridge.poll(0.26, ctx));
    IRIGE_CHECK(bridge.last_applied_seq() == 1u && act.dirty && undo_stack.undo_count() == 1u);
    IRIGE_CHECK(console_contains(console, "[Bridge] Synced HeroMesh from Blender"));

    const auto* hero = rt.scene().find_node_by_name("HeroMesh");
    IRIGE_CHECK(hero != nullptr && hero->type == irige::scene::NodeType::MeshInstance);
    IRIGE_CHECK(std::abs(hero->transform.position.x - 4.0f) < 1e-4f);
    IRIGE_CHECK(std::abs(hero->transform.rotation_deg.y - 45.0f) < 1e-4f);

    IRIGE_CHECK(check_headless_zero_alloc_poll() == 0);

    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    IRIGE_CHECK(write_text_file(
        manifest,
        "seq=1\naction=sync_model\nnode_name=HeroMesh\nasset_path=assets/models/hero.glb\nposition=99,0,0\n"));
    IRIGE_CHECK(!bridge.poll(0.26, ctx));
    IRIGE_CHECK(std::abs(rt.scene().find_node_by_name("HeroMesh")->transform.position.x - 4.0f) < 1e-4f);

    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    IRIGE_CHECK(write_text_file(manifest, "broken_line\nseq=not_valid\n"));
    IRIGE_CHECK(!bridge.poll(0.26, ctx));
    IRIGE_CHECK(std::abs(rt.scene().find_node_by_name("HeroMesh")->transform.position.x - 4.0f) < 1e-4f);

    rt.enter_play_mode();
    IRIGE_CHECK(check_headless_zero_alloc_poll() == 0);
    rt.stop_play_mode();

    bridge.shutdown();
    rt.shutdown();
    fs::remove_all(tmp_proj, ec);
    std::cout << "[PASS] test_blender_bridge_headless\n";
    return 0;
}

int run_editor_blender_ux_and_bridge_checks(
    irige::editor::EditorApp& editor,
    irige::core::LinearArena& arena,
    irige::core::FrameTimer& timer,
    const std::filesystem::path& project_root) {
    namespace fs = std::filesystem;
    using namespace irige::editor;
    std::error_code ec;

    IRIGE_CHECK(editor.new_scene());
    IRIGE_CHECK(editor.keymap() == EditorKeymap::Blender);
    IRIGE_CHECK(editor.is_inspector_visible());
    IRIGE_CHECK(editor.blender_bridge().is_watching());

    editor.tick_and_render(arena, timer);
    ImGui::SetWindowFocus("3D Viewport");

    auto press_key = [&](ImGuiKey key, bool shift = false) {
        ImGuiIO& io = ImGui::GetIO();
        if (shift) {
            io.AddKeyEvent(ImGuiMod_Shift, true);
            io.AddKeyEvent(ImGuiKey_LeftShift, true);
        }
        io.AddKeyEvent(key, true);
        editor.tick_and_render(arena, timer);
        io.AddKeyEvent(key, false);
        if (shift) {
            io.AddKeyEvent(ImGuiKey_LeftShift, false);
            io.AddKeyEvent(ImGuiMod_Shift, false);
        }
        editor.tick_and_render(arena, timer);
    };

    press_key(ImGuiKey_R);
    IRIGE_CHECK(editor.gizmo_operation() == GizmoOperation::Rotate);
    press_key(ImGuiKey_X);
    IRIGE_CHECK(editor.gizmo_axis_lock() == GizmoAxisLock::X);
    press_key(ImGuiKey_X);
    IRIGE_CHECK(editor.gizmo_axis_lock() == GizmoAxisLock::None);
    press_key(ImGuiKey_S);
    IRIGE_CHECK(editor.gizmo_operation() == GizmoOperation::Scale);
    press_key(ImGuiKey_G);
    IRIGE_CHECK(editor.gizmo_operation() == GizmoOperation::Translate);

    press_key(ImGuiKey_N);
    IRIGE_CHECK(!editor.is_inspector_visible());
    press_key(ImGuiKey_N);
    IRIGE_CHECK(editor.is_inspector_visible());

    press_key(ImGuiKey_Keypad1);
    IRIGE_CHECK(std::abs(editor.camera().yaw_deg - (-90.0f)) < 1e-3f);
    IRIGE_CHECK(std::abs(editor.camera().pitch_deg) < 1e-3f);
    press_key(ImGuiKey_Keypad3);
    IRIGE_CHECK(std::abs(editor.camera().yaw_deg - 180.0f) < 1e-3f);
    press_key(ImGuiKey_Keypad7);
    IRIGE_CHECK(editor.camera().pitch_deg <= -84.9f);
    editor.set_keymap(EditorKeymap::Standard);
    press_key(ImGuiKey_E);
    IRIGE_CHECK(editor.gizmo_operation() == GizmoOperation::Rotate);
    editor.set_keymap(EditorKeymap::Blender);

    press_key(ImGuiKey_A, true);
    IRIGE_CHECK(ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId));
    press_key(ImGuiKey_Escape);

    const std::size_t undo_before = editor.undo_stack().undo_count();
    EditorContext spawn_ctx{};
    spawn_ctx.runtime = &editor.runtime();
    spawn_ctx.pipeline = &editor.render_pipeline();
    spawn_ctx.console = &editor.console();
    spawn_ctx.selected_node_id = editor.selected_node_id();
    spawn_ctx.actions_user_data = &editor;
    spawn_ctx.record_undo_fn = [](void* u, const char* lbl) noexcept { static_cast<EditorApp*>(u)->record_undo(lbl); };
    IRIGE_CHECK(spawn_editor_node(spawn_ctx, irige::scene::NodeType::MeshInstance, editor.scene().root_id(), "MeshInstance", "Add MeshInstance") != irige::scene::kInvalidNodeId);
    IRIGE_CHECK(editor.undo_stack().undo_count() == undo_before + 1u);
    IRIGE_CHECK(editor.undo());

    const fs::path bridge_proj = fs::temp_directory_path(ec) / "irige_bridge_live_proj";
    fs::remove_all(bridge_proj, ec);
    ProjectManifest pm{};
    std::string pm_err;
    IRIGE_CHECK(ProjectManager::create_project(bridge_proj, "BlenderBridgeLiveTest", project_root / "assets", pm, pm_err));
    IRIGE_CHECK(editor.switch_project(pm));

    const fs::path live_glb = bridge_proj / "assets" / "models" / "live_prop.glb";
    const fs::path manifest = editor.blender_bridge().manifest_path();
    editor.blender_bridge().set_poll_interval(0.05);

    auto sync_and_wait_tris = [&](const char* src_glb, const char* manifest_text, std::uint32_t expected_tris) -> int {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        IRIGE_CHECK(fs::copy_file(project_root / "assets" / "models" / src_glb, live_glb, fs::copy_options::overwrite_existing, ec));
        IRIGE_CHECK(write_text_file(manifest, manifest_text));
        for (int i = 0; i < 60; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(12));
            editor.tick_and_render(arena, timer);
            const auto* n = editor.scene().find_node_by_name("LiveProp");
            const auto* g = (n && n->model_cache_idx >= 0) ? editor.cached_model(n->model_cache_idx) : nullptr;
            if (g && g->total_triangles == expected_tris && editor.render_pipeline().asset_streamer().pending_count() == 0u) {
                return 0;
            }
        }
        return 1;
    };

    IRIGE_CHECK(sync_and_wait_tris(
        "sample_pillar.glb",
        "seq=1\naction=sync_model\nnode_name=LiveProp\nasset_path=assets/models/live_prop.glb\n"
        "position=6.0,14.0,-8.0\nrotation_deg=0.0,30.0,0.0\nscale=1.5,1.5,1.5\n",
        32u) == 0);
    IRIGE_CHECK(console_contains(editor.console(), "[Bridge] Synced LiveProp from Blender"));

    // Overwrite live_prop.glb with sample_character.glb (108 tris) + seq=2 -> force cache invalidation & async reload
    IRIGE_CHECK(sync_and_wait_tris(
        "sample_character.glb",
        "seq=2\naction=sync_model\nnode_name=LiveProp\nasset_path=assets/models/live_prop.glb\n"
        "position=12.0,15.0,-4.0\nrotation_deg=0.0,90.0,0.0\nscale=2.0,2.0,2.0\n",
        108u) == 0);
    const auto* updated_node = editor.scene().find_node_by_name("LiveProp");
    IRIGE_CHECK(updated_node != nullptr);
    IRIGE_CHECK(std::abs(updated_node->transform.position.x - 12.0f) < 1e-4f);
    IRIGE_CHECK(std::abs(updated_node->transform.rotation_deg.y - 90.0f) < 1e-4f);

    editor.blender_bridge().set_poll_interval(0.25);
    IRIGE_CHECK(check_editor_zero_allocs(editor, arena, timer, 20) == 0);

    editor.enter_play_mode();
    IRIGE_CHECK(check_editor_zero_allocs(editor, arena, timer, 20) == 0);
    editor.stop_play_mode();

    IRIGE_CHECK(editor.switch_project(ProjectManager::starter_project(project_root)));
    fs::remove_all(bridge_proj, ec);
    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);
    std::cout << "[PASS] run_editor_blender_ux_and_bridge_checks\n";
    return 0;
}

}  // namespace irige::tests
