#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string_view>

#include "assets/asset_streamer.hpp"
#include "assets/gltf_importer.hpp"
#include "assets/skeleton.hpp"
#include "core/arena.hpp"
#include "core/profiler.hpp"
#include "core/service_registry.hpp"
#include "irige/script_api.h"
#include "rhi/bone_palette_buffer.hpp"
#include "rhi/framebuffer.hpp"
#include "rhi/gpu_cull_pass.hpp"
#include "rhi/ibl_pass.hpp"
#include "rhi/instanced_pass.hpp"
#include "rhi/mesh_library.hpp"
#include "rhi/mesh_pass.hpp"
#include "rhi/renderer.hpp"
#include "rhi/shadow_pass.hpp"
#include "rhi/sky_pass.hpp"
#include "rhi/texture.hpp"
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
    int initial_shadow_pcf_radius{1};
    bool use_offscreen_fbo{true};
    TextureBudgetConfig texture_budget{};
    void* log_user_data{nullptr};
    void (*log_fn)(void* user, IrigeLogLevel level, const char* msg) noexcept{nullptr};
};

struct RenderStats {
    std::uint32_t draw_calls{0};
    std::uint32_t visible_entities{0};
    std::uint32_t total_entities{0};
};

/// Owns all OpenGL 4.5 RHI render passes (`GLRenderer`, `Framebuffer`, `ShadowPass`, `InstancedPass`,
/// `MeshPass`, `MeshLibrary`, `AssetStreamer`, and glTF `GpuMeshModel` cache) and executes the Shadow +
/// PBR Color pipeline from `EngineRuntime` state using zero-allocation `LinearArena` staging.
class RenderPipeline {
public:
    static constexpr std::size_t kMaxModelAssets = 32;

    RenderPipeline() = default;
    ~RenderPipeline();

    RenderPipeline(const RenderPipeline&) = delete;
    RenderPipeline& operator=(const RenderPipeline&) = delete;

    bool init(const RenderPipelineInitDesc& desc);
    void shutdown() noexcept;
    void register_services(core::EngineServiceRegistry& registry) noexcept;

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
    void set_shadow_pcf_radius(int radius) noexcept {
        shadow_pcf_radius_ = (radius < 0) ? 0 : (radius > 2 ? 2 : radius);
    }
    [[nodiscard]] int shadow_pcf_radius() const noexcept { return shadow_pcf_radius_; }
    void set_wireframe(bool enabled) noexcept;
    void begin_backbuffer_pass(int width, int height) noexcept;
    void upload_terrain(const MeshDataView& mesh);

    /// Synchronous two-phase glTF import used during scene loading / starter setup / undo restore.
    bool assign_node_model(scene::SceneNode& node, std::string_view raw_path);

    /// Asynchronous background glTF streaming request used by editor workflows.
    bool request_node_model_async(
        scene::SceneNode& node,
        std::string_view raw_path,
        runtime::EngineRuntime* runtime = nullptr);

    /// Invalidates any cached GPU model matching `raw_path` and resets referencing node cache indices.
    bool invalidate_model_cache(
        std::string_view raw_path,
        runtime::EngineRuntime* runtime = nullptr);

    /// Forces cache invalidation and asynchronously reloads `raw_path` via `AssetStreamer`.
    bool invalidate_and_reload_model_async(
        scene::SceneNode& node,
        std::string_view raw_path,
        runtime::EngineRuntime* runtime = nullptr);

    /// Pumps up to `max_uploads_per_frame` background-decoded models to OpenGL (0 allocs when empty).
    std::size_t pump_streaming_uploads(
        runtime::EngineRuntime* runtime = nullptr,
        std::size_t max_uploads_per_frame = 1u);

    /// Deterministically drains all pending background decodes and uploads them to OpenGL.
    std::size_t flush_streaming_uploads(runtime::EngineRuntime* runtime = nullptr);

    /// Updates `GL_TEXTURE_BASE_LEVEL` across all loaded model textures with zero allocations/reloads.
    void apply_mip_bias(int mip_bias) noexcept;

    /// Updates `TextureQuality` and applies its mip bias across all loaded textures live.
    void set_texture_quality(TextureQuality quality) noexcept;

    /// Updates full `TextureBudgetConfig` (optionally re-streaming cached models if compression toggled).
    void set_texture_budget(const TextureBudgetConfig& config, bool reload_cached_models = false);

    /// Re-queues cached models on the background streamer using current `texture_budget_`.
    void reload_cached_models_async();

    void clear_model_cache() noexcept;
    [[nodiscard]] const assets::GpuMeshModel* cached_model(int cache_idx) const noexcept;
    [[nodiscard]] std::size_t cached_model_count() const noexcept;
    [[nodiscard]] scene::LocalBounds lookup_node_bounds(const scene::SceneNode& node) const noexcept;
    [[nodiscard]] const assets::Skeleton* lookup_node_skeleton(const scene::SceneNode& node) const noexcept;
    [[nodiscard]] assets::StreamStatus node_streaming_status(const scene::SceneNode& node) const noexcept;
    [[nodiscard]] bool copy_node_streaming_error(
        const scene::SceneNode& node,
        char* dst,
        std::size_t cap) const noexcept;

    [[nodiscard]] std::size_t texture_vram_bytes() const noexcept;
    [[nodiscard]] std::size_t total_vram_bytes() const noexcept;
    [[nodiscard]] const TextureCompressionCaps& compression_caps() const noexcept { return compression_caps_; }
    [[nodiscard]] const TextureBudgetConfig& texture_budget() const noexcept { return texture_budget_; }
    [[nodiscard]] TextureCompressionFormat active_compression_format() const noexcept {
        return texture_budget_.enable_compression
            ? compression_caps_.preferred
            : TextureCompressionFormat::Uncompressed;
    }

    void reset_last_stats(std::uint32_t total_entities = 0u) noexcept {
        last_stats_ = RenderStats{0u, 0u, total_entities};
    }

    [[nodiscard]] IRenderer* renderer() noexcept { return active_renderer_; }
    [[nodiscard]] const IRenderer* renderer() const noexcept { return active_renderer_; }
    [[nodiscard]] const Framebuffer& viewport_framebuffer() const noexcept { return viewport_fbo_; }
    [[nodiscard]] const ShadowPass& shadow_pass() const noexcept { return shadow_pass_; }
    [[nodiscard]] const SkyPass& sky_pass() const noexcept { return sky_pass_; }
    [[nodiscard]] const IblPass& ibl_pass() const noexcept { return ibl_pass_; }
    [[nodiscard]] const InstancedPass& instanced_pass() const noexcept { return instanced_pass_; }
    [[nodiscard]] const GpuCullPass& gpu_cull_pass() const noexcept { return gpu_cull_pass_; }
    [[nodiscard]] const MeshPass& mesh_pass() const noexcept { return mesh_pass_; }
    [[nodiscard]] const MeshLibrary& mesh_library() const noexcept { return mesh_library_; }
    [[nodiscard]] assets::AssetStreamer& asset_streamer() noexcept { return asset_streamer_; }
    [[nodiscard]] const assets::AssetStreamer& asset_streamer() const noexcept { return asset_streamer_; }
    [[nodiscard]] const RenderStats& last_stats() const noexcept { return last_stats_; }
    [[nodiscard]] bool is_wireframe() const noexcept { return wireframe_; }

private:
    struct CachedModelAsset {
        char path[scene::kMaxScriptPathLen]{};
        char alias_path[scene::kMaxScriptPathLen]{};
        assets::GpuMeshModel model{};
        bool loaded{false};
    };

    void log_message(IrigeLogLevel level, const char* msg) const noexcept;
    [[nodiscard]] bool is_resolved_path_cached(std::string_view resolved_path) const noexcept;
    void handle_streamed_model_ready(
        std::string_view resolved_path,
        assets::GpuMeshModel&& model,
        bool success,
        std::string_view error) noexcept;

    RenderStats render_to_target(
        const runtime::EngineRuntime& runtime,
        core::LinearArena& frame_arena,
        core::FrameProfiler* profiler,
        bool to_backbuffer,
        int target_w,
        int target_h) noexcept;

    std::uint32_t render_shadow_cascades(
        const runtime::EngineRuntime& runtime,
        core::LinearArena& frame_arena,
        core::FrameProfiler* profiler,
        FrameUniforms& frame,
        float aspect,
        bool sun_active,
        bool terrain_active,
        bool swarm_drawable,
        bool use_gpu_cull,
        std::uint32_t total_entities,
        std::uint32_t raw_gpu_count,
        std::span<const IrigeInstanceData> char_shadow_instances,
        std::span<DrawElementsIndirectCommand> char_cmd_scratch) noexcept;

    static void hook_upload_terrain(void* user, const MeshDataView& mesh);
    static bool hook_assign_node_model(void* user, scene::SceneNode& node, std::string_view raw_path);
    static void hook_clear_model_cache(void* user) noexcept;
    static scene::LocalBounds hook_lookup_node_bounds(void* user, const scene::SceneNode& node) noexcept;
    static const assets::Skeleton* hook_lookup_node_skeleton(void* user, const scene::SceneNode& node) noexcept;
    static void hook_resize_shadow_map(void* user, int resolution) noexcept;

    static bool hook_streamer_is_cached(void* user, std::string_view path) noexcept;
    static void hook_streamer_on_ready(
        void* user,
        std::string_view path,
        assets::GpuMeshModel&& model,
        bool success,
        std::string_view error) noexcept;

    GLRenderer owned_renderer_{};
    IRenderer* active_renderer_{nullptr};
    bool initialized_owned_renderer_{false};

    Framebuffer viewport_fbo_{};
    MeshLibrary mesh_library_{};
    InstancedPass instanced_pass_{};
    GpuCullPass gpu_cull_pass_{};
    std::uint32_t last_gpu_cull_entities_{0u};
    ShadowPass shadow_pass_{};
    SkyPass sky_pass_{};
    IblPass ibl_pass_{};
    MeshPass mesh_pass_{};
    BonePaletteBuffer bone_palette_{};
    int shadow_pcf_radius_{1};

    TextureCompressionCaps compression_caps_{};
    TextureBudgetConfig texture_budget_{};
    assets::AssetStreamer asset_streamer_{};
    core::EngineServiceRegistry* bound_registry_{nullptr};
    core::ServiceAdapter<assets::AssetStreamer, &assets::AssetStreamer::shutdown> streaming_service_{};
    core::ServiceAdapter<RenderPipeline, &RenderPipeline::shutdown> render_service_{};
    std::array<CachedModelAsset, kMaxModelAssets> model_cache_{};
    runtime::EngineRuntime* active_upload_runtime_{nullptr};

    std::filesystem::path exe_dir_{};
    std::filesystem::path project_root_{};
    std::filesystem::path engine_root_{};

    void* log_user_data_{nullptr};
    void (*log_fn_)(void* user, IrigeLogLevel level, const char* msg) noexcept{nullptr};

    RenderStats last_stats_{};
    bool wireframe_{false};
};

}  // namespace irige::rhi
