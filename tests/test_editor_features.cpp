#include "tests/test_harness.hpp"

#include <chrono>
#include <cmath>
#include <string>
#include <thread>
#include <glm/glm.hpp>

#include "core/arena.hpp"
#include "core/timer.hpp"
#include "editor/editor_app.hpp"
#include "rhi/gl_loader.hpp"

namespace irige::tests {

int run_editor_features_checks(
    irige::editor::EditorApp& editor,
    irige::core::LinearArena& arena,
    irige::core::FrameTimer& timer,
    const std::filesystem::path& project_root) {
    namespace fs = std::filesystem;
    std::error_code ec;

    // Active ImGuizmo Translate/Rotate/Scale zero-alloc verification on selected MeshInstance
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

    // Viewport click-to-pick on SamplePillar screen projection + smooth camera frame (F)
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

    // Live EditorApp Save -> New -> Load & Project Switching round-trip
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

    // Profiler tab active zero-alloc verification + Live mipmap bias + background async streaming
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

    // EditorApp Undo/Redo (zero heap allocs, Play isolation, clear on New Scene)
    {
        IRIGE_CHECK(editor.new_scene());
        IRIGE_CHECK(!editor.can_undo() && !editor.can_redo());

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

        IRIGE_CHECK(editor.can_undo() && !editor.can_redo() && editor.undo_stack().undo_count() == 2u);

        editor.enter_play_mode();
        IRIGE_CHECK(!editor.can_undo() && !editor.undo() && !editor.redo());
        editor.stop_play_mode();
        IRIGE_CHECK(editor.can_undo());

        g_cpp_new_allocs.store(0, std::memory_order_relaxed);
        g_track_allocs.store(true, std::memory_order_relaxed);
        IRIGE_CHECK(editor.undo());
        IRIGE_CHECK(std::abs(editor.scene().find_node(pillar_id)->transform.position.x - pillar_orig_x) < 1e-4f);
        IRIGE_CHECK(editor.selected_node_id() == added_id);

        IRIGE_CHECK(editor.undo());
        IRIGE_CHECK(editor.scene().node_count() == base_count && !editor.can_undo() && editor.can_redo());

        IRIGE_CHECK(editor.redo() && editor.scene().node_count() == base_count + 1u);
        IRIGE_CHECK(editor.redo());
        g_track_allocs.store(false, std::memory_order_relaxed);
        IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
        IRIGE_CHECK(std::abs(editor.scene().find_node(pillar_id)->transform.position.x - (pillar_orig_x + 11.5f)) < 1e-4f);
        IRIGE_CHECK(!editor.can_redo());

        IRIGE_CHECK(editor.new_scene() && !editor.can_undo() && !editor.can_redo());
    }

    return 0;
}

}  // namespace irige::tests
