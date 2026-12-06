#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string_view>

#include "assets/gltf_importer.hpp"
#include "assets/skeleton.hpp"
#include "core/arena.hpp"
#include "core/profiler.hpp"
#include "irige/script_api.h"
#include "rhi/bone_palette_buffer.hpp"
#include "rhi/framebuffer.hpp"
#include "rhi/instanced_pass.hpp"
#include "rhi/mesh_library.hpp"
#include "rhi/mesh_pass.hpp"
#include "rhi/renderer.hpp"
#include "rhi/shadow_pass.hpp"
#include "scene/picking.hpp"
#include "scene/scene.hpp"

namespace irige::runtime {
class EngineRuntime;
struct RuntimeHooks;
}

namespace irige::rhi {

struct RenderPipelineInitDesc {
    IRenderer* external_renderer{nullptr};
    ProcAddressFn proc_loader{nullptr};
    std::filesystem::path exe_dir{};
    std::filesystem::path project_root{};
    std::filesystem::path engine_root{};
    int initial_viewport_w{960};
    int initial_viewport_h{540};
    int initial_shadow_res{2048};
    bool use_offscreen_fbo{true};
    void* log_user_data{nullptr};
    void (*log_fn)(void* user, IrigeLogLevel level, const char* msg) noexcept{nullptr};
};

struct RenderStats {
    std::uint32_t draw_calls{0};
    std::uint32_t visible_entities{0};
    std::uint32_t total_entities{0};
};

/// Owns all OpenGL 4.5 RHI render passes (`GLRenderer`, `Framebuffer`, `ShadowPass`, `InstancedPass`,
/// `MeshPass`, `MeshLibrary`, and glTF `GpuMeshModel` cache) and executes the Shadow + Offscreen PBR
/// Color pipeline from `EngineRuntime` state using zero-allocation `LinearArena` staging.
class RenderPipeline {
public:
    static constexpr std::size_t kMaxModelAssets = 32;

    RenderPipeline() = default;
    ~RenderPipeline();

    RenderPipeline(const RenderPipeline&) = delete;
    RenderPipeline& operator=(const RenderPipeline&) = delete;

    bool init(const RenderPipelineInitDesc& desc);
    void shutdown() noexcept;

    void set_project_paths(
        const std::filesystem::path& project_root,
        const std::filesystem::path& exe_dir,
        const std::filesystem::path& engine_root);

    /// Populates render-related function pointers on `hooks` targeting this pipeline.
    void fill_runtime_hooks(runtime::RuntimeHooks& hooks) noexcept;

    /// Executes full Shadow + Offscreen PBR Color render passes into `viewport_fbo_` from `runtime` state.
    RenderStats render_frame(
        const runtime::EngineRuntime& runtime,
        core::LinearArena& frame_arena,
        core::FrameProfiler* profiler = nullptr) noexcept;

    /// Executes full Shadow + Direct-to-Backbuffer PBR Color passes without an offscreen editor FBO.
    RenderStats render_backbuffer(
        const runtime::EngineRuntime& runtime,
        core::LinearArena& frame_arena,
        int width,
        int height,
        core::FrameProfiler* profiler = nullptr) noexcept;

    void resize_viewport(int width, int height) noexcept {
        if (viewport_fbo_.is_valid()) {
            viewport_fbo_.resize(width, height);
        }
    }
    void resize_shadow_map(int resolution) noexcept { shadow_pass_.resize(resolution); }
    void set_wireframe(bool enabled) noexcept;
    void begin_backbuffer_pass(int width, int height) noexcept;
    void upload_terrain(const MeshDataView& mesh);

    bool assign_node_model(scene::SceneNode& node, std::string_view raw_path);
    void clear_model_cache() noexcept;
    [[nodiscard]] const assets::GpuMeshModel* cached_model(int cache_idx) const noexcept;
    [[nodiscard]] scene::LocalBounds lookup_node_bounds(const scene::SceneNode& node) const noexcept;
    [[nodiscard]] const assets::Skeleton* lookup_node_skeleton(const scene::SceneNode& node) const noexcept;

    void reset_last_stats(std::uint32_t total_entities = 0u) noexcept {
        last_stats_ = RenderStats{0u, 0u, total_entities};
    }

    [[nodiscard]] IRenderer* renderer() noexcept { return active_renderer_; }
    [[nodiscard]] const IRenderer* renderer() const noexcept { return active_renderer_; }
    [[nodiscard]] const Framebuffer& viewport_framebuffer() const noexcept { return viewport_fbo_; }
    [[nodiscard]] const ShadowPass& shadow_pass() const noexcept { return shadow_pass_; }
    [[nodiscard]] const InstancedPass& instanced_pass() const noexcept { return instanced_pass_; }
    [[nodiscard]] const MeshPass& mesh_pass() const noexcept { return mesh_pass_; }
    [[nodiscard]] const MeshLibrary& mesh_library() const noexcept { return mesh_library_; }
    [[nodiscard]] const RenderStats& last_stats() const noexcept { return last_stats_; }
    [[nodiscard]] bool is_wireframe() const noexcept { return wireframe_; }

private:
    struct CachedModelAsset {
        char path[scene::kMaxScriptPathLen]{};
        assets::GpuMeshModel model{};
        bool loaded{false};
    };

    void log_message(IrigeLogLevel level, const char* msg) const noexcept;
    RenderStats render_to_target(
        const runtime::EngineRuntime& runtime,
        core::LinearArena& frame_arena,
        core::FrameProfiler* profiler,
        bool to_backbuffer,
        int target_w,
        int target_h) noexcept;

    static void hook_upload_terrain(void* user, const MeshDataView& mesh);
    static bool hook_assign_node_model(void* user, scene::SceneNode& node, std::string_view raw_path);
    static void hook_clear_model_cache(void* user) noexcept;
    static scene::LocalBounds hook_lookup_node_bounds(void* user, const scene::SceneNode& node) noexcept;
    static const assets::Skeleton* hook_lookup_node_skeleton(void* user, const scene::SceneNode& node) noexcept;
    static void hook_resize_shadow_map(void* user, int resolution) noexcept;

    GLRenderer owned_renderer_{};
    IRenderer* active_renderer_{nullptr};
    bool initialized_owned_renderer_{false};

    Framebuffer viewport_fbo_{};
    MeshLibrary mesh_library_{};
    InstancedPass instanced_pass_{};
    ShadowPass shadow_pass_{};
    MeshPass mesh_pass_{};
    BonePaletteBuffer bone_palette_{};
    std::array<CachedModelAsset, kMaxModelAssets> model_cache_{};

    std::filesystem::path exe_dir_{};
    std::filesystem::path project_root_{};
    std::filesystem::path engine_root_{};

    void* log_user_data_{nullptr};
    void (*log_fn_)(void* user, IrigeLogLevel level, const char* msg) noexcept{nullptr};

    RenderStats last_stats_{};
    bool wireframe_{false};
};

}  // namespace irige::rhi
