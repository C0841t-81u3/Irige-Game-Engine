#pragma once

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <memory>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include "rhi/renderer.hpp"

#define IRIGE_CHECK(cond)                                                                                \
    do {                                                                                                 \
        if (!(cond)) {                                                                                   \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " (" << #cond << ")\n";             \
            return 1;                                                                                    \
        }                                                                                                \
    } while (false)

namespace irige::core {
class FrameTimer;
class LinearArena;
}  // namespace irige::core

namespace irige::editor {
class EditorApp;
}  // namespace irige::editor

namespace irige::tests {

inline std::atomic<bool> g_track_allocs{false};
inline std::atomic<std::size_t> g_cpp_new_allocs{0};
inline std::atomic<std::size_t> g_imgui_allocs{0};

void* test_imgui_alloc(std::size_t sz, void*) noexcept;
void test_imgui_free(void* ptr, void*) noexcept;

struct GlTestContext {
    GLFWwindow* window{nullptr};
    std::unique_ptr<irige::rhi::IRenderer> renderer{};
    bool available{false};

    bool init(const std::filesystem::path& project_root);
    void shutdown() noexcept;
};

int test_arena_and_console();
int test_scene_hierarchy_and_terrain_clamping();
int test_scene_serialization(const std::filesystem::path& project_root);

int test_ecs_10k_cull_and_pack();
int test_gpu_cull_lod_headless(const std::filesystem::path& project_root);
int test_gpu_cull_lod_gpu(const std::filesystem::path& project_root, GlTestContext& gl);
int test_physics_spatial_hash_and_character();
int test_frame_profiler_and_heightmap_ffi();
int test_viewport_picking();

int test_audio_engine_null_backend(const std::filesystem::path& project_root);
int test_skeletal_animation_cpu(const std::filesystem::path& project_root);

int test_native_script_host_and_hot_reload(const std::filesystem::path& exe_dir);
int test_project_manager(const std::filesystem::path& project_root);
int test_undo_stack_unit();
int test_blender_keymap_unit();
int test_blender_bridge_headless(
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& project_root);

int test_two_phase_gltf_cpu_decode(const std::filesystem::path& project_root);
int test_gltf_compression_and_streaming_gpu(
    const std::filesystem::path& project_root,
    GlTestContext& gl);

int test_rhi_passes(const std::filesystem::path& project_root, GlTestContext& gl);
int test_csm_sky_ibl_headless(const std::filesystem::path& project_root);
int test_csm_sky_ibl_gpu(
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& project_root,
    GlTestContext& gl);

int test_engine_runtime_headless(
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& project_root);
int test_game_exporter_and_standalone_runtime(
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& project_root);
int test_standalone_pipeline_backbuffer(
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& project_root,
    GlTestContext& gl);

int test_editor_workspace(
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& project_root,
    GlTestContext& gl);

int run_editor_features_checks(
    irige::editor::EditorApp& editor,
    irige::core::LinearArena& arena,
    irige::core::FrameTimer& timer,
    const std::filesystem::path& project_root);

int run_editor_blender_ux_and_bridge_checks(
    irige::editor::EditorApp& editor,
    irige::core::LinearArena& arena,
    irige::core::FrameTimer& timer,
    const std::filesystem::path& project_root);

int run_editor_gpu_cull_lod_checks(
    irige::editor::EditorApp& editor,
    irige::core::LinearArena& arena,
    irige::core::FrameTimer& timer);

}  // namespace irige::tests
