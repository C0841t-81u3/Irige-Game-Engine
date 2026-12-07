#include "tests/test_harness.hpp"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>
#include <glm/glm.hpp>

#include "assets/gltf_importer.hpp"
#include "assets/skeleton.hpp"
#include "core/arena.hpp"
#include "core/profiler.hpp"
#include "core/service_registry.hpp"
#include "core/timer.hpp"
#include "editor/console_log.hpp"
#include "editor/game_exporter.hpp"
#include "rhi/gl_loader.hpp"
#include "rhi/render_pipeline.hpp"
#include "runtime/engine_runtime.hpp"
#include "scene/project_manifest.hpp"

namespace irige::tests {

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
    IRIGE_CHECK(rt.service_registry().service_count() == 5u);
    IRIGE_CHECK(rt.service_registry().find_service(irige::core::EngineServiceId::Scene) != nullptr);
    IRIGE_CHECK(rt.service_registry().find_service(irige::core::EngineServiceId::Physics) != nullptr);
    IRIGE_CHECK(rt.service_registry().find_service(irige::core::EngineServiceId::Animation) != nullptr);
    IRIGE_CHECK(rt.service_registry().find_service(irige::core::EngineServiceId::Audio) != nullptr);
    IRIGE_CHECK(rt.service_registry().find_service(irige::core::EngineServiceId::Script) != nullptr);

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

    rt.enter_play_mode();
    IRIGE_CHECK(rt.simulation_state() == irige::runtime::SimulationState::Playing);
    IRIGE_CHECK(rt.is_follow_camera_active());
    IRIGE_CHECK(rt.audio_engine().is_node_playing(rt.scene().beacon_audio_node_id()));
    rt.set_character_test_input(1.0f, 0.0f, true, false);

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
    IRIGE_CHECK(player_mid_node != nullptr && player_mid_node->animation.clip_index == 1);
    const auto* player_anim = rt.find_animation_player(rt.scene().player_node_id());
    IRIGE_CHECK(player_anim != nullptr && player_anim->active_bone_count() == 8u);
    IRIGE_CHECK(player_anim->current_clip() == 1);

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

    rt.toggle_pause_mode();
    IRIGE_CHECK(rt.simulation_state() == irige::runtime::SimulationState::Paused);
    IRIGE_CHECK(!rt.audio_engine().is_node_playing(rt.scene().beacon_audio_node_id()));
    rt.stop_play_mode();
    IRIGE_CHECK(rt.simulation_state() == irige::runtime::SimulationState::Stopped);
    IRIGE_CHECK(!rt.audio_engine().is_node_playing(rt.scene().beacon_audio_node_id()));
    IRIGE_CHECK(glm::length(rt.scene().find_node(rt.scene().player_node_id())->transform.position - player_before) < 1e-4f);
    IRIGE_CHECK(std::abs(rt.scene().sun().azimuth_rad - sun_before) < 1e-4f);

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
        IRIGE_CHECK(prop_player != nullptr && prop_player->current_clip() == 1);
        IRIGE_CHECK(prop_player->is_blending() && anim_prop->animation.clip_index == 1);

        rt.stop_play_mode();
        IRIGE_CHECK(anim_prop->animation.clip_index == 0);

        rt.script_host().unload_node(anim_prop_id);
        rt.scene().remove_node(anim_prop_id);
        rt.sync_all_animations(false);
    }

    rt.shutdown();
    IRIGE_CHECK(rt.service_registry().service_count() == 0u);
    std::cout << "[PASS] test_engine_runtime_headless\n";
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
    IRIGE_CHECK(res.files_copied >= 8u && res.total_bytes > 0u);
    IRIGE_CHECK(fs::exists(res.runtime_binary, ec));
    IRIGE_CHECK(fs::exists(export_dir / "project.irige", ec));
    IRIGE_CHECK(fs::is_directory(export_dir / "shaders", ec));
    IRIGE_CHECK(fs::exists(export_dir / "shaders" / "pbr_skinned.vert", ec));
    IRIGE_CHECK(fs::exists(export_dir / "assets" / "models" / "sample_character.glb", ec));
    IRIGE_CHECK(fs::exists(export_dir / "assets" / "models" / "sample_pillar.glb", ec));
    IRIGE_CHECK(fs::exists(export_dir / "assets" / "scenes" / "default.irige", ec));
    IRIGE_CHECK(fs::exists(export_dir / "assets" / "audio" / "beacon_chime.wav", ec));
    IRIGE_CHECK(fs::is_directory(export_dir / "scripts", ec));

#if defined(_WIN32)
    const std::string cmd =
        "cd /d \"" + export_dir.string() + "\" && \"" + res.runtime_binary.string() +
        "\" --max-frames 5 --null-audio";
    const std::string low_cmd =
        "cd /d \"" + export_dir.string() + "\" && \"" + res.runtime_binary.string() +
        "\" --quality low --max-frames 3 --null-audio";
    const std::string ultra_cmd =
        "cd /d \"" + export_dir.string() + "\" && \"" + res.runtime_binary.string() +
        "\" --quality ultra --max-frames 3 --null-audio";
#else
    const std::string cmd =
        "cd \"" + export_dir.string() + "\" && \"./" + res.runtime_binary.filename().string() +
        "\" --max-frames 5 --null-audio";
    const std::string low_cmd =
        "cd \"" + export_dir.string() + "\" && \"./" + res.runtime_binary.filename().string() +
        "\" --quality low --max-frames 3 --null-audio";
    const std::string ultra_cmd =
        "cd \"" + export_dir.string() + "\" && \"./" + res.runtime_binary.filename().string() +
        "\" --quality ultra --max-frames 3 --null-audio";
#endif
    IRIGE_CHECK(std::system(cmd.c_str()) == 0);
    IRIGE_CHECK(std::system(low_cmd.c_str()) == 0);
    IRIGE_CHECK(std::system(ultra_cmd.c_str()) == 0);

    irige::editor::ExportRequest bad_req = req;
    bad_req.output_dir.clear();
    const auto bad_res = irige::editor::GameExporter::export_project(bad_req);
    IRIGE_CHECK(!bad_res.success && !bad_res.error_message.empty());

    fs::remove_all(export_dir, ec);
    std::cout << "[PASS] test_game_exporter_and_standalone_runtime\n";
    return 0;
}

int test_standalone_pipeline_backbuffer(
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& project_root,
    GlTestContext& gl) {
    if (!gl.available) {
        std::cout << "[SKIP] test_standalone_pipeline_backbuffer\n";
        return 0;
    }

    auto standalone_pipe = std::make_unique<irige::rhi::RenderPipeline>();
    irige::rhi::RenderPipelineInitDesc pdesc{};
    pdesc.proc_loader = glfwGetProcAddress;
    pdesc.exe_dir = exe_dir;
    pdesc.project_root = project_root;
    pdesc.engine_root = project_root;
    pdesc.use_offscreen_fbo = false;
    pdesc.initial_shadow_res = irige::rhi::shadow_resolution_for_preset(irige::rhi::QualityPreset::Low);
    pdesc.initial_shadow_pcf_radius = irige::rhi::shadow_pcf_radius_for_preset(irige::rhi::QualityPreset::Low);
    pdesc.texture_budget = irige::rhi::make_texture_budget_for_preset(irige::rhi::QualityPreset::Low);
    IRIGE_CHECK(standalone_pipe->init(pdesc));
    IRIGE_CHECK(standalone_pipe->shadow_pass().resolution() == 1024);
    IRIGE_CHECK(standalone_pipe->shadow_pcf_radius() == 0);
    IRIGE_CHECK(standalone_pipe->texture_budget().quality == irige::rhi::TextureQuality::Low);
    IRIGE_CHECK(standalone_pipe->renderer() != nullptr);
    IRIGE_CHECK(!standalone_pipe->viewport_framebuffer().is_valid());

    auto standalone_rt = std::make_unique<irige::runtime::EngineRuntime>();
    irige::runtime::RuntimeHooks hooks{};
    hooks.force_null_audio = true;
    standalone_pipe->fill_runtime_hooks(hooks);
    IRIGE_CHECK(standalone_rt->init(
        exe_dir, project_root, project_root, irige::rhi::QualityPreset::Low, hooks));
    standalone_pipe->register_services(standalone_rt->service_registry());
    IRIGE_CHECK(standalone_rt->service_registry().service_count() == 7u);

    standalone_rt->setup_starter_scene();
    standalone_rt->enter_play_mode();
    standalone_rt->set_character_test_input(1.0f, 0.0f, true, false);

    irige::core::LinearArena arena(8u * 1024u * 1024u);
    irige::core::FrameTimer timer(1.0 / 60.0);
    irige::core::FrameProfiler pipe_profiler;
    irige::runtime::RuntimeControlInput ctrl{};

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
    IRIGE_CHECK(bb_stats.draw_calls == 17u);
    IRIGE_CHECK(bb_stats.total_entities == 10000u);
    IRIGE_CHECK(pipe_profiler.stats(irige::core::ProfilePass::ShadowPass).raw_ms > 0.0);
    IRIGE_CHECK(pipe_profiler.stats(irige::core::ProfilePass::ColorPass).raw_ms > 0.0);
    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

    standalone_rt->shutdown();
    standalone_pipe->shutdown();
    IRIGE_CHECK(standalone_rt->service_registry().service_count() == 0u);

    std::cout << "[PASS] test_standalone_pipeline_backbuffer\n";
    return 0;
}

}  // namespace irige::tests
