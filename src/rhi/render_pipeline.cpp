#include "rhi/render_pipeline.hpp"

#include <cstdio>
#include <string>

#include "runtime/engine_runtime.hpp"

namespace irige::rhi {

RenderPipeline::~RenderPipeline() {
    shutdown();
}

void RenderPipeline::log_message(IrigeLogLevel level, const char* msg) const noexcept {
    if (msg && log_fn_) {
        log_fn_(log_user_data_, level, msg);
    }
}

bool RenderPipeline::init(const RenderPipelineInitDesc& desc) {
    shutdown();

    exe_dir_ = desc.exe_dir;
    project_root_ = desc.project_root;
    engine_root_ = desc.engine_root;
    log_user_data_ = desc.log_user_data;
    log_fn_ = desc.log_fn;

    if (desc.external_renderer != nullptr) {
        active_renderer_ = desc.external_renderer;
        initialized_owned_renderer_ = false;
    } else {
        RendererInitDesc r_desc{};
        r_desc.backend = BackendAPI::OpenGL45;
        r_desc.proc_loader = desc.proc_loader;
        r_desc.vert_shader_path = runtime::EngineRuntime::resolve_asset_file(
            exe_dir_, project_root_, engine_root_, "shaders/pbr_terrain.vert");
        r_desc.frag_shader_path = runtime::EngineRuntime::resolve_asset_file(
            exe_dir_, project_root_, engine_root_, "shaders/pbr_terrain.frag");
        if (!owned_renderer_.init(r_desc)) {
            log_message(IRIGE_LOG_ERROR, "[RHI] Failed to initialize GLRenderer");
            return false;
        }
        active_renderer_ = &owned_renderer_;
        initialized_owned_renderer_ = true;
    }

    if (desc.use_offscreen_fbo &&
        !viewport_fbo_.create(desc.initial_viewport_w, desc.initial_viewport_h)) {
        log_message(IRIGE_LOG_ERROR, "[RHI] Failed to create offscreen viewport FBO");
        shutdown();
        return false;
    }

    if (!mesh_library_.create()) {
        log_message(IRIGE_LOG_ERROR, "[RHI] Failed to create static mesh megabuffer");
        shutdown();
        return false;
    }

    const std::string inst_vert = runtime::EngineRuntime::resolve_asset_file(
        exe_dir_, project_root_, engine_root_, "shaders/pbr_instanced.vert");
    const std::string inst_frag = runtime::EngineRuntime::resolve_asset_file(
        exe_dir_, project_root_, engine_root_, "shaders/pbr_instanced.frag");
    if (!instanced_pass_.init(inst_vert, inst_frag)) {
        log_message(IRIGE_LOG_ERROR, "[RHI] Failed to initialize GPU indirect instanced pass");
        shutdown();
        return false;
    }

    const std::string cull_count = runtime::EngineRuntime::resolve_asset_file(
        exe_dir_, project_root_, engine_root_, "shaders/cull_lod_count.comp");
    const std::string cull_prefix = runtime::EngineRuntime::resolve_asset_file(
        exe_dir_, project_root_, engine_root_, "shaders/cull_lod_prefix.comp");
    const std::string cull_scatter = runtime::EngineRuntime::resolve_asset_file(
        exe_dir_, project_root_, engine_root_, "shaders/cull_lod_scatter.comp");
    if (!gpu_cull_pass_.init(cull_count, cull_prefix, cull_scatter)) {
        log_message(IRIGE_LOG_WARN, "[RHI] GPU compute culling unavailable; CPU culling fallback active");
    }

    const ShadowShaderPaths shadow_paths{
        runtime::EngineRuntime::resolve_asset_file(exe_dir_, project_root_, engine_root_, "shaders/shadow_terrain.vert"),
        runtime::EngineRuntime::resolve_asset_file(exe_dir_, project_root_, engine_root_, "shaders/shadow_terrain.frag"),
        runtime::EngineRuntime::resolve_asset_file(exe_dir_, project_root_, engine_root_, "shaders/shadow_instanced.vert"),
        runtime::EngineRuntime::resolve_asset_file(exe_dir_, project_root_, engine_root_, "shaders/shadow_instanced.frag"),
        runtime::EngineRuntime::resolve_asset_file(exe_dir_, project_root_, engine_root_, "shaders/shadow_mesh.vert"),
        runtime::EngineRuntime::resolve_asset_file(exe_dir_, project_root_, engine_root_, "shaders/shadow_mesh.frag"),
        runtime::EngineRuntime::resolve_asset_file(exe_dir_, project_root_, engine_root_, "shaders/shadow_skinned.vert"),
    };
    if (!shadow_pass_.init(shadow_paths, desc.initial_shadow_res)) {
        log_message(IRIGE_LOG_ERROR, "[RHI] Failed to initialize 3-cascade directional shadow pass");
        shutdown();
        return false;
    }
    set_shadow_pcf_radius(desc.initial_shadow_pcf_radius);

    const std::string sky_vert = runtime::EngineRuntime::resolve_asset_file(
        exe_dir_, project_root_, engine_root_, "shaders/sky_atmosphere.vert");
    const std::string sky_frag = runtime::EngineRuntime::resolve_asset_file(
        exe_dir_, project_root_, engine_root_, "shaders/sky_atmosphere.frag");
    if (!sky_pass_.init(sky_vert, sky_frag)) {
        log_message(IRIGE_LOG_ERROR, "[RHI] Failed to initialize atmospheric sky dome pass");
        shutdown();
        return false;
    }

    if (!ibl_pass_.init()) {
        log_message(IRIGE_LOG_ERROR, "[RHI] Failed to initialize procedural PBR IBL LUT");
        shutdown();
        return false;
    }

    const std::string mesh_vert = runtime::EngineRuntime::resolve_asset_file(
        exe_dir_, project_root_, engine_root_, "shaders/pbr_mesh.vert");
    const std::string mesh_skinned_vert = runtime::EngineRuntime::resolve_asset_file(
        exe_dir_, project_root_, engine_root_, "shaders/pbr_skinned.vert");
    const std::string mesh_frag = runtime::EngineRuntime::resolve_asset_file(
        exe_dir_, project_root_, engine_root_, "shaders/pbr_mesh.frag");
    if (!mesh_pass_.init(mesh_vert, mesh_skinned_vert, mesh_frag)) {
        log_message(IRIGE_LOG_ERROR, "[RHI] Failed to initialize glTF PBR mesh pass");
        shutdown();
        return false;
    }

    if (!bone_palette_.init()) {
        log_message(IRIGE_LOG_ERROR, "[RHI] Failed to initialize GPU bone palette SSBO");
        shutdown();
        return false;
    }

    compression_caps_ = probe_texture_compression_caps();
    texture_budget_ = desc.texture_budget;

    assets::AssetStreamerCallbacks streamer_cb{};
    streamer_cb.user_data = this;
    streamer_cb.is_path_cached = &RenderPipeline::hook_streamer_is_cached;
    streamer_cb.on_model_ready = &RenderPipeline::hook_streamer_on_ready;
    asset_streamer_.set_callbacks(streamer_cb);
    asset_streamer_.set_compression_caps(compression_caps_);
    asset_streamer_.start();

    char tex_buf[192];
    std::snprintf(
        tex_buf, sizeof(tex_buf),
        "[RHI/Textures] Compression: %s | Quality: %s (Mip +%d, Max %dpx) | Budget: %u MB",
        texture_compression_format_name(active_compression_format()),
        texture_quality_name(texture_budget_.quality),
        mip_bias_for_quality(texture_budget_.quality),
        max_texture_dimension_for_quality(texture_budget_.quality),
        texture_budget_.vram_budget_mb);
    log_message(IRIGE_LOG_INFO, tex_buf);

    return true;
}

void RenderPipeline::register_services(core::EngineServiceRegistry& registry) noexcept {
    bound_registry_ = &registry;
    streaming_service_.bind("AssetStreamingService", &asset_streamer_);
    render_service_.bind("RenderService", this);
    registry.register_service(core::EngineServiceId::AssetStreaming, &streaming_service_);
    registry.register_service(core::EngineServiceId::Render, &render_service_);
}

void RenderPipeline::shutdown() noexcept {
    if (bound_registry_) {
        core::EngineServiceRegistry* reg = bound_registry_;
        bound_registry_ = nullptr;
        reg->unregister_service(core::EngineServiceId::Render);
        reg->unregister_service(core::EngineServiceId::AssetStreaming);
    }
    active_upload_runtime_ = nullptr;
    asset_streamer_.shutdown();
    clear_model_cache();
    bone_palette_.shutdown();
    mesh_pass_.shutdown();
    ibl_pass_.shutdown();
    sky_pass_.shutdown();
    shadow_pass_.shutdown();
    shadow_pcf_radius_ = 1;
    gpu_cull_pass_.shutdown();
    last_gpu_cull_entities_ = 0u;
    instanced_pass_.shutdown();
    mesh_library_.destroy();
    viewport_fbo_.destroy();
    active_renderer_ = nullptr;
    initialized_owned_renderer_ = false;
    compression_caps_ = {};
    texture_budget_ = {};
    last_stats_ = {};
}

void RenderPipeline::set_project_paths(
    const std::filesystem::path& project_root,
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& engine_root) {
    project_root_ = project_root;
    exe_dir_ = exe_dir;
    engine_root_ = engine_root;
}

void RenderPipeline::fill_runtime_hooks(runtime::RuntimeHooks& hooks) noexcept {
    hooks.render_user_data = this;
    hooks.upload_terrain = &RenderPipeline::hook_upload_terrain;
    hooks.assign_node_model = &RenderPipeline::hook_assign_node_model;
    hooks.clear_model_cache = &RenderPipeline::hook_clear_model_cache;
    hooks.lookup_node_bounds = &RenderPipeline::hook_lookup_node_bounds;
    hooks.lookup_node_skeleton = &RenderPipeline::hook_lookup_node_skeleton;
    hooks.resize_shadow_map = &RenderPipeline::hook_resize_shadow_map;
}

void RenderPipeline::set_wireframe(bool enabled) noexcept {
    wireframe_ = enabled;
    if (active_renderer_) {
        active_renderer_->set_wireframe(wireframe_);
    }
}

void RenderPipeline::begin_backbuffer_pass(int width, int height) noexcept {
    if (active_renderer_) {
        active_renderer_->begin_backbuffer_pass(width, height);
    }
}

void RenderPipeline::upload_terrain(const MeshDataView& mesh) {
    if (active_renderer_) {
        active_renderer_->upload_terrain(mesh);
    }
}

void RenderPipeline::hook_upload_terrain(void* user, const MeshDataView& mesh) {
    if (auto* self = static_cast<RenderPipeline*>(user)) {
        self->upload_terrain(mesh);
    }
}

bool RenderPipeline::hook_assign_node_model(void* user, scene::SceneNode& node, std::string_view raw_path) {
    auto* self = static_cast<RenderPipeline*>(user);
    return self ? self->assign_node_model(node, raw_path) : false;
}

void RenderPipeline::hook_clear_model_cache(void* user) noexcept {
    if (auto* self = static_cast<RenderPipeline*>(user)) {
        self->clear_model_cache();
    }
}

scene::LocalBounds RenderPipeline::hook_lookup_node_bounds(void* user, const scene::SceneNode& node) noexcept {
    const auto* self = static_cast<const RenderPipeline*>(user);
    return self ? self->lookup_node_bounds(node) : scene::LocalBounds{};
}

const assets::Skeleton* RenderPipeline::hook_lookup_node_skeleton(
    void* user,
    const scene::SceneNode& node) noexcept {
    const auto* self = static_cast<const RenderPipeline*>(user);
    return self ? self->lookup_node_skeleton(node) : nullptr;
}

void RenderPipeline::hook_resize_shadow_map(void* user, int resolution) noexcept {
    if (auto* self = static_cast<RenderPipeline*>(user)) {
        self->resize_shadow_map(resolution);
    }
}

bool RenderPipeline::hook_streamer_is_cached(void* user, std::string_view path) noexcept {
    const auto* self = static_cast<const RenderPipeline*>(user);
    return self ? self->is_resolved_path_cached(path) : false;
}

void RenderPipeline::hook_streamer_on_ready(
    void* user,
    std::string_view path,
    assets::GpuMeshModel&& model,
    bool success,
    std::string_view error) noexcept {
    if (auto* self = static_cast<RenderPipeline*>(user)) {
        self->handle_streamed_model_ready(path, std::move(model), success, error);
    }
}

}  // namespace irige::rhi
