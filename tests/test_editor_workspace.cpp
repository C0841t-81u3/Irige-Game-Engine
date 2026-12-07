#include "tests/test_harness.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <thread>
#include <vector>
#include <imgui.h>
#include <glm/glm.hpp>

#include "core/arena.hpp"
#include "core/timer.hpp"
#include "editor/editor_app.hpp"
#include "rhi/gl_loader.hpp"

namespace irige::tests {

int test_editor_workspace(
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& project_root,
    GlTestContext& gl) {
    if (!gl.available || !gl.window || !gl.renderer) {
        std::cout << "[SKIP] test_editor_workspace\n";
        return 0;
    }

    namespace fs = std::filesystem;
    std::error_code ec;
    ImGui::SetAllocatorFunctions(&test_imgui_alloc, &test_imgui_free, nullptr);

    const fs::path test_history_file = fs::temp_directory_path(ec) / "irige_stage5_test_recent.txt";
    fs::remove(test_history_file, ec);

    irige::core::LinearArena arena(16u * 1024u * 1024u);
    irige::core::FrameTimer timer(1.0 / 60.0);
    irige::editor::EditorApp editor;
    IRIGE_CHECK(editor.init(
        gl.window,
        gl.renderer.get(),
        irige::rhi::QualityPreset::Low,
        exe_dir,
        project_root,
        false,
        nullptr,
        test_history_file,
        true));
    IRIGE_CHECK(editor.runtime().service_registry().service_count() == 8u);
    IRIGE_CHECK(editor.runtime().service_registry().find_service(
                    irige::core::EngineServiceId::BlenderBridge) != nullptr);
    IRIGE_CHECK(editor.scene().node_count() == 8);
    IRIGE_CHECK(editor.audio_engine().is_initialized() && editor.audio_engine().is_null_backend());
    IRIGE_CHECK(editor.audio_engine().loaded_source_count() >= 1u);
    IRIGE_CHECK(editor.console().count() >= 3);
    IRIGE_CHECK(irige_ecs_count(editor.ecs_world()) == 10000u);
    IRIGE_CHECK(editor.shadow_pass().is_valid() && editor.shadow_pass().resolution() == 2048);
    IRIGE_CHECK(editor.physics_world() != nullptr && irige_physics_collider_count(editor.physics_world()) >= 1u);

    const auto* player_init = editor.scene().find_node(editor.scene().player_node_id());
    IRIGE_CHECK(player_init != nullptr && player_init->type == irige::scene::NodeType::CharacterBody3D);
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
    IRIGE_CHECK(player_gpu->skeleton.bone_count() == 8u && player_gpu->skeleton.clips.size() == 2u);

    for (int i = 0; i < 4; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(18));
        editor.tick_and_render(arena, timer);
    }
    IRIGE_CHECK(editor.viewport_framebuffer().is_valid());
    IRIGE_CHECK(editor.viewport_framebuffer().width() > 100 && editor.viewport_framebuffer().height() > 100);
    IRIGE_CHECK(editor.last_draw_calls() == 17u);
    IRIGE_CHECK(editor.last_total_entities() == 10000u);
    IRIGE_CHECK(editor.last_visible_entities() > 0u && editor.last_visible_entities() < 10000u);

    editor.scene().swarm().frustum_culling = false;
    editor.tick_and_render(arena, timer);
    IRIGE_CHECK(editor.last_visible_entities() == 10000u && editor.last_draw_calls() == 17u);
    editor.scene().swarm().frustum_culling = true;
    editor.tick_and_render(arena, timer);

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
        IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
        IRIGE_CHECK(g_imgui_allocs.load(std::memory_order_relaxed) == 0);
    }

    editor.scene().swarm().entity_count = 0u;
    editor.respawn_swarm();
    editor.tick_and_render(arena, timer);
    IRIGE_CHECK(editor.last_total_entities() == 0u && editor.last_visible_entities() == 0u && editor.last_draw_calls() == 13u);

    editor.scene().swarm().entity_count = IRIGE_ECS_MAX_ENTITIES;
    editor.scene().swarm().frustum_culling = false;
    editor.respawn_swarm();
    editor.tick_and_render(arena, timer);
    IRIGE_CHECK(editor.last_total_entities() == IRIGE_ECS_MAX_ENTITIES);
    IRIGE_CHECK(editor.last_visible_entities() == IRIGE_ECS_MAX_ENTITIES && editor.last_draw_calls() == 17u);

    editor.scene().swarm().entity_count = 10000u;
    editor.scene().swarm().frustum_culling = true;
    editor.respawn_swarm();
    editor.tick_and_render(arena, timer);
    IRIGE_CHECK(editor.last_total_entities() == 10000u);

    editor.scene().find_node(editor.scene().swarm_node_id())->active = false;
    editor.tick_and_render(arena, timer);
    IRIGE_CHECK(editor.last_draw_calls() == 13u && editor.last_visible_entities() == 0u);
    editor.scene().find_node(editor.scene().swarm_node_id())->active = true;
    editor.tick_and_render(arena, timer);
    IRIGE_CHECK(editor.last_draw_calls() == 17u);

    const glm::vec3 cam_before_input = editor.camera().position;
    ImGui::GetIO().AddInputCharacter('w');
    ImGui::GetIO().WantTextInput = true;
    ImGui::GetIO().AddKeyEvent(ImGuiKey_W, true);
    editor.tick_and_render(arena, timer);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_W, false);
    ImGui::GetIO().WantTextInput = false;
    IRIGE_CHECK(glm::length(editor.camera().position - cam_before_input) < 1e-6f);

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

    std::vector<IrigeInstanceData> pre_play_instances(10000u);
    std::array<IrigeDrawBucket, IRIGE_ECS_MESH_COUNT> pre_play_buckets{};
    const std::uint32_t pre_play_count = irige_ecs_cull_and_pack(
        editor.ecs_world(), nullptr, 0u, pre_play_instances.data(),
        static_cast<std::uint32_t>(pre_play_instances.size()),
        pre_play_buckets.data(), static_cast<std::uint32_t>(pre_play_buckets.size()));
    IRIGE_CHECK(pre_play_count == 10000u);

    const float sun_pre_play = editor.scene().sun().azimuth_rad;
    const float cam_y_pre_play = editor.camera().position.y;
    const glm::vec3 player_pre_play_pos = editor.scene().find_node(editor.scene().player_node_id())->transform.position;
    editor.enter_play_mode();
    IRIGE_CHECK(editor.simulation_state() == irige::editor::SimulationState::Playing);
    IRIGE_CHECK(editor.is_follow_camera_active());
    const float cam_z_after_play_start = editor.camera().position.z;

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

    for (int i = 0; i < 24; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(18));
        editor.tick_and_render(arena, timer);
    }
    const auto* player_mid_play = editor.scene().find_node(editor.scene().player_node_id());
    IRIGE_CHECK(player_mid_play != nullptr);
    IRIGE_CHECK(player_mid_play->transform.position.z < player_pre_play_pos.z - 0.5f);
    IRIGE_CHECK(player_mid_play->transform.position.z >= 24.5f);
    IRIGE_CHECK(editor.camera().position.z < cam_z_after_play_start - 0.3f);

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
    IRIGE_CHECK(irige_ecs_cull_and_pack(
                    editor.ecs_world(), nullptr, 0u, post_stop_instances.data(),
                    static_cast<std::uint32_t>(post_stop_instances.size()),
                    pre_play_buckets.data(), static_cast<std::uint32_t>(pre_play_buckets.size())) == 10000u);
    IRIGE_CHECK(std::abs(post_stop_instances[0].model[12] - pre_play_instances[0].model[12]) < 1e-5f);
    IRIGE_CHECK(std::abs(post_stop_instances[0].model[14] - pre_play_instances[0].model[14]) < 1e-5f);

    editor.enter_play_mode();
    editor.toggle_pause_mode();
    IRIGE_CHECK(editor.simulation_state() == irige::editor::SimulationState::Paused);
    const float sun_at_pause = editor.scene().sun().azimuth_rad;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    editor.tick_and_render(arena, timer);
    IRIGE_CHECK(std::abs(editor.scene().sun().azimuth_rad - sun_at_pause) < 1e-6f);
    editor.stop_play_mode();

    auto* swarm_node = editor.scene().find_node(editor.scene().swarm_node_id());
    IRIGE_CHECK(swarm_node != nullptr);
    irige::scene::Scene::set_node_script(*swarm_node, "fixtures/irige_ecs_script_fixture");
    IRIGE_CHECK(editor.script_host().sync_node(swarm_node->id, swarm_node->script_path, true, true, true));
    IRIGE_CHECK(irige_ecs_count(editor.ecs_world()) == 512u);
    editor.script_host().unload_node(swarm_node->id);
    swarm_node->script_path[0] = '\0';

    if (run_editor_features_checks(editor, arena, timer, project_root) != 0) {
        fs::remove(test_history_file, ec);
        editor.shutdown();
        return 1;
    }

    if (run_editor_blender_ux_and_bridge_checks(editor, arena, timer, project_root) != 0) {
        fs::remove(test_history_file, ec);
        editor.shutdown();
        return 1;
    }

    if (run_editor_gpu_cull_lod_checks(editor, arena, timer) != 0) {
        fs::remove(test_history_file, ec);
        editor.shutdown();
        return 1;
    }

    fs::remove(test_history_file, ec);
    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);
    editor.shutdown();
    std::cout << "[PASS] test_editor_workspace\n";
    return 0;
}

}  // namespace irige::tests
