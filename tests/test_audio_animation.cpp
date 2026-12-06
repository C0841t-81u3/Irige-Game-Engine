#include "tests/test_harness.hpp"

#include <cmath>
#include <string>
#include <glm/glm.hpp>

#include "animation/animation_player.hpp"
#include "assets/gltf_importer.hpp"
#include "assets/skeleton.hpp"
#include "audio/audio_engine.hpp"
#include "scene/scene.hpp"

namespace irige::tests {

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

    const auto bad_id = scene.add_node("MissingAudio", irige::scene::NodeType::AudioSource3D, scene.root_id());
    auto* bad = scene.find_node(bad_id);
    IRIGE_CHECK(bad != nullptr);
    irige::scene::Scene::set_node_audio(*bad, "assets/audio/does_not_exist.wav");
    IRIGE_CHECK(!engine.sync_node_source(*bad, (project_root / bad->audio.audio_path).string()));
    IRIGE_CHECK(engine.is_node_failed(bad_id));
    IRIGE_CHECK(!engine.is_node_loaded(bad_id));
    IRIGE_CHECK(engine.loaded_source_count() == 2u);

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

}  // namespace irige::tests
