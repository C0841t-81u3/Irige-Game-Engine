#include "rhi/render_pipeline.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "irige/c_api.h"
#include "runtime/engine_runtime.hpp"

namespace irige::rhi {

namespace {

void copy_path_cstr(char* dst, std::size_t cap, std::string_view src) noexcept {
    if (cap == 0) {
        return;
    }
    const std::size_t n = std::min(src.size(), cap - 1u);
    if (n > 0) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

void extract_frustum_planes(const glm::mat4& vp, float out_planes[24]) noexcept {
    const glm::vec4 row0{vp[0][0], vp[1][0], vp[2][0], vp[3][0]};
    const glm::vec4 row1{vp[0][1], vp[1][1], vp[2][1], vp[3][1]};
    const glm::vec4 row2{vp[0][2], vp[1][2], vp[2][2], vp[3][2]};
    const glm::vec4 row3{vp[0][3], vp[1][3], vp[2][3], vp[3][3]};

    const glm::vec4 raw[6] = {
        row3 + row0,  // Left
        row3 - row0,  // Right
        row3 + row1,  // Bottom
        row3 - row1,  // Top
        row3 + row2,  // Near
        row3 - row2,  // Far
    };

    for (int i = 0; i < 6; ++i) {
        const float len = glm::length(glm::vec3(raw[i]));
        const glm::vec4 norm = (len > 1e-6f) ? (raw[i] / len) : glm::vec4{0.0f, 1.0f, 0.0f, 0.0f};
        out_planes[i * 4 + 0] = norm.x;
        out_planes[i * 4 + 1] = norm.y;
        out_planes[i * 4 + 2] = norm.z;
        out_planes[i * 4 + 3] = norm.w;
    }
}

}  // namespace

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
        log_message(IRIGE_LOG_ERROR, "[RHI] Failed to initialize directional shadow pass");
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

void RenderPipeline::shutdown() noexcept {
    active_upload_runtime_ = nullptr;
    asset_streamer_.shutdown();
    clear_model_cache();
    bone_palette_.shutdown();
    mesh_pass_.shutdown();
    shadow_pass_.shutdown();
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

void RenderPipeline::clear_model_cache() noexcept {
    asset_streamer_.clear_requests();
    for (auto& slot : model_cache_) {
        slot.model.destroy();
        slot.path[0] = '\0';
        slot.alias_path[0] = '\0';
        slot.loaded = false;
    }
}

std::size_t RenderPipeline::cached_model_count() const noexcept {
    std::size_t count = 0u;
    for (const auto& slot : model_cache_) {
        if (slot.loaded && slot.model.is_valid()) {
            ++count;
        }
    }
    return count;
}

const assets::GpuMeshModel* RenderPipeline::cached_model(int cache_idx) const noexcept {
    if (cache_idx < 0 || static_cast<std::size_t>(cache_idx) >= kMaxModelAssets) {
        return nullptr;
    }
    const auto& slot = model_cache_[static_cast<std::size_t>(cache_idx)];
    return (slot.loaded && slot.model.is_valid()) ? &slot.model : nullptr;
}

scene::LocalBounds RenderPipeline::lookup_node_bounds(const scene::SceneNode& node) const noexcept {
    if (node.type == scene::NodeType::MeshInstance) {
        if (const assets::GpuMeshModel* model = cached_model(node.model_cache_idx)) {
            return scene::LocalBounds{model->aabb_min, model->aabb_max, true};
        }
    }
    return scene::LocalBounds{};
}

const assets::Skeleton* RenderPipeline::lookup_node_skeleton(const scene::SceneNode& node) const noexcept {
    if (node.type == scene::NodeType::MeshInstance || node.type == scene::NodeType::CharacterBody3D) {
        if (const assets::GpuMeshModel* model = cached_model(node.model_cache_idx)) {
            if (model->is_skinned()) {
                return &model->skeleton;
            }
        }
    }
    return nullptr;
}

bool RenderPipeline::is_resolved_path_cached(std::string_view resolved_path) const noexcept {
    if (resolved_path.empty()) {
        return false;
    }
    for (const auto& slot : model_cache_) {
        if (slot.loaded && std::string_view(slot.path) == resolved_path) {
            return true;
        }
    }
    return false;
}

bool RenderPipeline::assign_node_model(scene::SceneNode& node, std::string_view raw_path) {
    if (raw_path.empty()) {
        node.asset_path[0] = '\0';
        node.model_cache_idx = -1;
        return true;
    }

    scene::Scene::set_node_asset(node, raw_path);
    const std::string resolved = runtime::EngineRuntime::resolve_asset_file(
        exe_dir_, project_root_, engine_root_, raw_path);

    for (std::size_t i = 0; i < kMaxModelAssets; ++i) {
        if (model_cache_[i].loaded &&
            (std::string_view(model_cache_[i].path) == resolved ||
             std::string_view(model_cache_[i].path) == raw_path ||
             std::string_view(model_cache_[i].alias_path) == raw_path)) {
            node.model_cache_idx = static_cast<int>(i);
            return true;
        }
    }

    int free_idx = -1;
    for (std::size_t i = 0; i < kMaxModelAssets; ++i) {
        if (!model_cache_[i].loaded) {
            free_idx = static_cast<int>(i);
            break;
        }
    }
    if (free_idx < 0) {
        log_message(IRIGE_LOG_ERROR, "[Assets] Model cache limit (32) reached");
        return false;
    }

    auto& slot = model_cache_[static_cast<std::size_t>(free_idx)];
    std::string err;
    if (!assets::GltfImporter::load(resolved, slot.model, err, texture_budget_, &compression_caps_)) {
        node.model_cache_idx = -1;
        char err_buf[384];
        std::snprintf(err_buf, sizeof(err_buf), "[Assets] Failed to import '%.*s': %s",
                      static_cast<int>(std::min<std::size_t>(raw_path.size(), 180)),
                      raw_path.data(),
                      err.c_str());
        log_message(IRIGE_LOG_ERROR, err_buf);
        return false;
    }

    copy_path_cstr(slot.path, sizeof(slot.path), resolved);
    copy_path_cstr(slot.alias_path, sizeof(slot.alias_path), raw_path);
    slot.loaded = true;
    node.model_cache_idx = free_idx;

    char ok_buf[256];
    std::snprintf(ok_buf, sizeof(ok_buf),
                  "[Assets] Imported '%s' (%zu prims, %u tris, %zu textures, %.2f MB VRAM)",
                  std::filesystem::path(resolved).filename().string().c_str(),
                  slot.model.primitives.size(),
                  slot.model.total_triangles,
                  slot.model.textures.size(),
                  static_cast<double>(slot.model.total_vram_bytes) / (1024.0 * 1024.0));
    log_message(IRIGE_LOG_INFO, ok_buf);
    return true;
}

bool RenderPipeline::request_node_model_async(
    scene::SceneNode& node,
    std::string_view raw_path,
    runtime::EngineRuntime* runtime) {
    if (raw_path.empty()) {
        node.asset_path[0] = '\0';
        node.model_cache_idx = -1;
        if (runtime) {
            runtime->mark_colliders_dirty();
            runtime->sync_node_animation(node);
        }
        return true;
    }

    scene::Scene::set_node_asset(node, raw_path);
    for (std::size_t i = 0; i < kMaxModelAssets; ++i) {
        if (model_cache_[i].loaded &&
            (std::string_view(model_cache_[i].path) == raw_path ||
             std::string_view(model_cache_[i].alias_path) == raw_path)) {
            node.model_cache_idx = static_cast<int>(i);
            if (runtime) {
                runtime->mark_colliders_dirty();
                runtime->sync_node_animation(node);
            }
            return true;
        }
    }

    const std::string resolved = runtime::EngineRuntime::resolve_asset_file(
        exe_dir_, project_root_, engine_root_, raw_path);
    for (std::size_t i = 0; i < kMaxModelAssets; ++i) {
        if (model_cache_[i].loaded && std::string_view(model_cache_[i].path) == resolved) {
            node.model_cache_idx = static_cast<int>(i);
            if (runtime) {
                runtime->mark_colliders_dirty();
                runtime->sync_node_animation(node);
            }
            return true;
        }
    }

    node.model_cache_idx = -1;
    if (runtime) {
        runtime->mark_colliders_dirty();
        runtime->sync_node_animation(node);
    }

    const bool queued = asset_streamer_.request_model(resolved, texture_budget_, raw_path, false);
    if (!queued) {
        log_message(IRIGE_LOG_ERROR, "[Streaming] Streaming request queue full or path invalid");
        return false;
    }

    char msg_buf[256];
    std::snprintf(msg_buf, sizeof(msg_buf),
                  "[Streaming] Queued '%s' for background decode",
                  std::filesystem::path(resolved).filename().string().c_str());
    log_message(IRIGE_LOG_INFO, msg_buf);
    return true;
}

void RenderPipeline::handle_streamed_model_ready(
    std::string_view resolved_path,
    assets::GpuMeshModel&& model,
    bool success,
    std::string_view error) noexcept {
    if (!success || !model.is_valid()) {
        char err_buf[384];
        std::snprintf(err_buf, sizeof(err_buf), "[Streaming] Failed '%.*s': %.*s",
                      static_cast<int>(std::min<std::size_t>(resolved_path.size(), 160)),
                      resolved_path.data(),
                      static_cast<int>(std::min<std::size_t>(error.size(), 160)),
                      error.data());
        log_message(IRIGE_LOG_ERROR, err_buf);
        return;
    }

    int target_idx = -1;
    for (std::size_t i = 0; i < kMaxModelAssets; ++i) {
        if (model_cache_[i].loaded && std::string_view(model_cache_[i].path) == resolved_path) {
            target_idx = static_cast<int>(i);
            break;
        }
    }
    if (target_idx < 0) {
        for (std::size_t i = 0; i < kMaxModelAssets; ++i) {
            if (!model_cache_[i].loaded) {
                target_idx = static_cast<int>(i);
                break;
            }
        }
    }
    if (target_idx < 0) {
        log_message(IRIGE_LOG_ERROR, "[Assets] Model cache limit (32) reached during streaming upload");
        return;
    }

    auto& slot = model_cache_[static_cast<std::size_t>(target_idx)];
    const bool replacing = slot.loaded;
    slot.model = std::move(model);
    copy_path_cstr(slot.path, sizeof(slot.path), resolved_path);
    slot.loaded = true;

    char ok_buf[256];
    std::snprintf(ok_buf, sizeof(ok_buf),
                  "[Assets] %s '%s' (%zu prims, %u tris, %zu textures, %.2f MB VRAM)",
                  replacing ? "Reloaded" : "Streamed",
                  std::filesystem::path(resolved_path).filename().string().c_str(),
                  slot.model.primitives.size(),
                  slot.model.total_triangles,
                  slot.model.textures.size(),
                  static_cast<double>(slot.model.total_vram_bytes) / (1024.0 * 1024.0));
    log_message(IRIGE_LOG_INFO, ok_buf);

    if (active_upload_runtime_ != nullptr) {
        bool need_collider_sync = false;
        for (scene::SceneNode& node : active_upload_runtime_->scene().nodes()) {
            if ((node.type != scene::NodeType::MeshInstance &&
                 node.type != scene::NodeType::CharacterBody3D) ||
                node.asset_path[0] == '\0') {
                continue;
            }
            const bool direct_match =
                (std::string_view(node.asset_path) == resolved_path) ||
                (slot.alias_path[0] != '\0' &&
                 std::string_view(node.asset_path) == std::string_view(slot.alias_path));
            bool matched = direct_match;
            if (!matched) {
                const std::string node_resolved = runtime::EngineRuntime::resolve_asset_file(
                    exe_dir_, project_root_, engine_root_, node.asset_path);
                matched = (node_resolved == resolved_path);
                if (matched && slot.alias_path[0] == '\0') {
                    copy_path_cstr(slot.alias_path, sizeof(slot.alias_path), node.asset_path);
                }
            }
            if (matched) {
                node.model_cache_idx = target_idx;
                active_upload_runtime_->sync_node_animation(node);
                if (node.type == scene::NodeType::MeshInstance) {
                    need_collider_sync = true;
                }
            }
        }
        if (need_collider_sync) {
            active_upload_runtime_->sync_physics_colliders();
        }
    }
}

std::size_t RenderPipeline::pump_streaming_uploads(
    runtime::EngineRuntime* runtime,
    std::size_t max_uploads_per_frame) {
    if (asset_streamer_.ready_upload_count() == 0u) {
        return 0u;
    }
    active_upload_runtime_ = runtime;
    const std::size_t uploaded = asset_streamer_.pump_gpu_uploads(max_uploads_per_frame);
    active_upload_runtime_ = nullptr;
    return uploaded;
}

std::size_t RenderPipeline::flush_streaming_uploads(runtime::EngineRuntime* runtime) {
    if (asset_streamer_.pending_count() == 0u) {
        return 0u;
    }
    active_upload_runtime_ = runtime;
    const std::size_t uploaded = asset_streamer_.flush_pending();
    active_upload_runtime_ = nullptr;
    return uploaded;
}

void RenderPipeline::apply_mip_bias(int mip_bias) noexcept {
    for (auto& slot : model_cache_) {
        if (!slot.loaded) {
            continue;
        }
        for (auto& tex : slot.model.textures) {
            tex.apply_mip_bias(mip_bias);
        }
    }
}

void RenderPipeline::set_texture_quality(TextureQuality quality) noexcept {
    texture_budget_.quality = quality;
    texture_budget_.vram_budget_mb = vram_budget_mb_for_quality(quality);
    apply_mip_bias(mip_bias_for_quality(quality));
}

void RenderPipeline::set_texture_budget(const TextureBudgetConfig& config, bool reload_cached_models) {
    const bool compression_changed = (texture_budget_.enable_compression != config.enable_compression);
    texture_budget_ = config;
    apply_mip_bias(mip_bias_for_quality(texture_budget_.quality));
    if (reload_cached_models && compression_changed) {
        reload_cached_models_async();
    }
}

void RenderPipeline::reload_cached_models_async() {
    for (const auto& slot : model_cache_) {
        if (slot.loaded && slot.path[0] != '\0') {
            asset_streamer_.request_model(slot.path, texture_budget_, slot.alias_path, true);
        }
    }
}

assets::StreamStatus RenderPipeline::node_streaming_status(const scene::SceneNode& node) const noexcept {
    if (node.model_cache_idx >= 0 || node.asset_path[0] == '\0') {
        return assets::StreamStatus::Idle;
    }
    if (asset_streamer_.pending_count() == 0u && asset_streamer_.failed_count() == 0u) {
        return assets::StreamStatus::Idle;
    }
    return asset_streamer_.query_status(node.asset_path);
}

bool RenderPipeline::copy_node_streaming_error(
    const scene::SceneNode& node,
    char* dst,
    std::size_t cap) const noexcept {
    if (!dst || cap == 0u || node.asset_path[0] == '\0') {
        if (dst && cap > 0u) {
            dst[0] = '\0';
        }
        return false;
    }
    return asset_streamer_.copy_error(node.asset_path, dst, cap);
}

std::size_t RenderPipeline::texture_vram_bytes() const noexcept {
    std::size_t bytes = 0u;
    for (const auto& slot : model_cache_) {
        if (!slot.loaded) {
            continue;
        }
        for (const auto& tex : slot.model.textures) {
            bytes += tex.vram_bytes();
        }
    }
    return bytes;
}

std::size_t RenderPipeline::total_vram_bytes() const noexcept {
    std::size_t total = 0u;
    if (active_renderer_) {
        total += active_renderer_->vram_bytes();
    }
    total += viewport_fbo_.vram_bytes();
    total += shadow_pass_.vram_bytes();
    total += instanced_pass_.vram_bytes();
    total += mesh_library_.vram_bytes();
    total += bone_palette_.vram_bytes();
    total += mesh_pass_.vram_bytes();
    for (const auto& slot : model_cache_) {
        if (slot.loaded) {
            total += slot.model.total_vram_bytes;
        }
    }
    return total;
}

RenderStats RenderPipeline::render_frame(
    const runtime::EngineRuntime& runtime,
    core::LinearArena& frame_arena,
    core::FrameProfiler* profiler) noexcept {
    return render_to_target(
        runtime,
        frame_arena,
        profiler,
        false,
        viewport_fbo_.width(),
        viewport_fbo_.height());
}

RenderStats RenderPipeline::render_backbuffer(
    const runtime::EngineRuntime& runtime,
    core::LinearArena& frame_arena,
    int width,
    int height,
    core::FrameProfiler* profiler) noexcept {
    return render_to_target(runtime, frame_arena, profiler, true, width, height);
}

RenderStats RenderPipeline::render_to_target(
    const runtime::EngineRuntime& runtime,
    core::LinearArena& frame_arena,
    core::FrameProfiler* profiler,
    bool to_backbuffer,
    int target_w,
    int target_h) noexcept {
    RenderStats stats{};
    if (!active_renderer_) {
        last_stats_ = stats;
        return stats;
    }

    const int safe_w = std::max(1, target_w);
    const int safe_h = std::max(1, target_h);

    const auto& scene = runtime.scene();
    const auto& camera = runtime.camera();
    const IrigeEcsWorld* ecs_world = runtime.ecs_world();

    instanced_pass_.begin_frame();
    bone_palette_.begin_frame();

    auto frame_slot = frame_arena.alloc_array<FrameUniforms>(1);
    if (frame_slot.empty()) {
        last_stats_ = stats;
        return stats;
    }

    auto& frame = frame_slot[0];
    const float aspect = static_cast<float>(safe_w) / static_cast<float>(safe_h);
    frame.view_proj = camera.projection_matrix(aspect) * camera.view_matrix();

    const scene::SceneNode* terrain_node = scene.find_node(scene.terrain_node_id());
    const bool terrain_active = !terrain_node || terrain_node->active;
    frame.model = terrain_active ? scene.world_matrix(scene.terrain_node_id()) : glm::mat4(1.0f);
    frame.camera_pos = camera.position;

    const auto& sun_cfg = scene.sun();
    frame.sun_dir = sun_cfg.direction();
    const scene::SceneNode* sun_node = scene.find_node(scene.sun_node_id());
    const bool sun_active = !sun_node || sun_node->active;
    frame.sun_color = sun_active ? sun_cfg.hdr_radiance() : glm::vec3(0.0f);
    frame.fog_density = sun_cfg.fog_density;

    const scene::SceneNode* swarm_node = scene.find_node(scene.swarm_node_id());
    const bool swarm_active = !swarm_node || swarm_node->active;
    const std::uint32_t total_entities = ecs_world ? irige_ecs_count(ecs_world) : 0u;
    std::uint32_t visible_entities = 0u;
    std::uint32_t draw_calls = 0u;

    // Pack active fallback CharacterBody3D capsules (when no glTF model is assigned)
    std::span<IrigeInstanceData> char_color_instances;
    std::span<IrigeInstanceData> char_shadow_instances;
    std::span<DrawElementsIndirectCommand> char_cmd_scratch;
    std::size_t char_color_count = 0u;
    std::size_t char_shadow_count = 0u;

    if (instanced_pass_.is_valid() && mesh_library_.is_valid()) {
        std::size_t max_chars = 0u;
        for (const auto& node : scene.nodes()) {
            if (node.active && node.type == scene::NodeType::CharacterBody3D &&
                !cached_model(node.model_cache_idx)) {
                ++max_chars;
            }
        }
        if (max_chars > 0u) {
            char_color_instances = frame_arena.alloc_array<IrigeInstanceData>(max_chars);
            char_shadow_instances = frame_arena.alloc_array<IrigeInstanceData>(max_chars);
            char_cmd_scratch = frame_arena.alloc_array<DrawElementsIndirectCommand>(InstancedPass::kMeshBuckets);
            for (const auto& node : scene.nodes()) {
                if (!node.active || node.type != scene::NodeType::CharacterBody3D ||
                    cached_model(node.model_cache_idx)) {
                    continue;
                }
                const float rad_scale = std::max(node.character.capsule_radius, 0.1f) / 0.46f;
                const float h_scale = std::max(node.character.capsule_height, 0.4f) * 0.5f;
                const glm::mat4 inst_mat = glm::scale(
                    scene.world_matrix(node.id),
                    glm::vec3{rad_scale, h_scale, rad_scale});

                IrigeInstanceData payload{};
                std::memcpy(payload.model, glm::value_ptr(inst_mat), sizeof(payload.model));
                payload.color_roughness[0] = node.albedo_tint.r;
                payload.color_roughness[1] = node.albedo_tint.g;
                payload.color_roughness[2] = node.albedo_tint.b;
                payload.color_roughness[3] = std::clamp(node.roughness_scale, 0.05f, 1.0f);

                if (char_color_count < char_color_instances.size()) {
                    char_color_instances[char_color_count++] = payload;
                }
                if (node.cast_shadows && char_shadow_count < char_shadow_instances.size()) {
                    char_shadow_instances[char_shadow_count++] = payload;
                }
            }
        }
    }

    // 1. Directional Shadow Map Pass (texel-snapped orthographic projection)
    if (shadow_pass_.is_valid()) {
        shadow_pass_.resize(static_cast<int>(sun_cfg.shadow_resolution));

        glm::vec3 cam_fwd_xz{camera.forward().x, 0.0f, camera.forward().z};
        if (glm::dot(cam_fwd_xz, cam_fwd_xz) > 1e-4f) {
            cam_fwd_xz = glm::normalize(cam_fwd_xz);
        } else {
            cam_fwd_xz = glm::vec3{0.0f, 0.0f, -1.0f};
        }
        const glm::vec3 shadow_focus = camera.position + cam_fwd_xz * (sun_cfg.shadow_radius * 0.45f);
        frame.light_view_proj = shadow_pass_.compute_light_view_proj(
            frame.sun_dir, shadow_focus, sun_cfg.shadow_radius);
        frame.shadow_map_texture = shadow_pass_.depth_texture();
        frame.shadow_enabled = (sun_active && sun_cfg.cast_shadows) ? 1.0f : 0.0f;
        frame.shadow_bias = sun_cfg.shadow_bias;

        if (sun_active && sun_cfg.cast_shadows) {
            std::span<IrigeInstanceData> shadow_inst_staging;
            std::span<DrawElementsIndirectCommand> shadow_cmds;
            std::array<IrigeDrawBucket, InstancedPass::kMeshBuckets> shadow_buckets{};
            std::uint32_t shadow_vis = 0u;

            if (swarm_active && total_entities > 0 && instanced_pass_.is_valid() && mesh_library_.is_valid()) {
                core::ScopedProfilePass cull_shadow(profiler, core::ProfilePass::CullAndPack);
                shadow_inst_staging = frame_arena.alloc_array<IrigeInstanceData>(total_entities);
                shadow_cmds = frame_arena.alloc_array<DrawElementsIndirectCommand>(InstancedPass::kMeshBuckets);
                if (!shadow_inst_staging.empty() && !shadow_cmds.empty()) {
                    float light_planes[24]{};
                    extract_frustum_planes(frame.light_view_proj, light_planes);
                    shadow_vis = irige_ecs_cull_and_pack(
                        ecs_world,
                        light_planes,
                        1u,
                        shadow_inst_staging.data(),
                        static_cast<std::uint32_t>(shadow_inst_staging.size()),
                        shadow_buckets.data(),
                        static_cast<std::uint32_t>(shadow_buckets.size()));
                }
            }

            {
                core::ScopedProfilePass shadow_scope(profiler, core::ProfilePass::ShadowPass);
                shadow_pass_.begin(frame.light_view_proj);
                if (terrain_active) {
                    shadow_pass_.draw_terrain(*active_renderer_, frame.model);
                    ++draw_calls;
                }
                if (shadow_vis > 0 && !shadow_inst_staging.empty() && !shadow_cmds.empty()) {
                    draw_calls += shadow_pass_.draw_instanced(
                        instanced_pass_,
                        mesh_library_,
                        std::span<const IrigeInstanceData>{shadow_inst_staging.data(), shadow_vis},
                        shadow_buckets,
                        shadow_cmds);
                }
                for (const auto& node : scene.nodes()) {
                    if (!node.active || !node.cast_shadows ||
                        (node.type != scene::NodeType::MeshInstance &&
                         node.type != scene::NodeType::CharacterBody3D)) {
                        continue;
                    }
                    if (const assets::GpuMeshModel* model = cached_model(node.model_cache_idx)) {
                        const std::span<const glm::mat4> skin_mats = model->is_skinned()
                            ? runtime.node_skin_matrices(node.id)
                            : std::span<const glm::mat4>{};
                        draw_calls += shadow_pass_.draw_model(
                            *model,
                            scene.world_matrix(node.id),
                            model->is_skinned() ? &bone_palette_ : nullptr,
                            skin_mats);
                    }
                }
                if (char_shadow_count > 0u && !char_cmd_scratch.empty()) {
                    draw_calls += shadow_pass_.draw_instanced_submesh(
                        instanced_pass_,
                        mesh_library_,
                        0u,
                        std::span<const IrigeInstanceData>{char_shadow_instances.data(), char_shadow_count},
                        char_cmd_scratch);
                }
                shadow_pass_.end();
            }
        }
    }

    // 2. Main Camera Frustum Cull & Pack for 10K Instanced Entities
    std::span<IrigeInstanceData> inst_staging;
    std::span<DrawElementsIndirectCommand> cmd_staging;
    std::array<IrigeDrawBucket, InstancedPass::kMeshBuckets> buckets{};

    if (swarm_active && total_entities > 0 && instanced_pass_.is_valid() && mesh_library_.is_valid()) {
        core::ScopedProfilePass cull_color(profiler, core::ProfilePass::CullAndPack);
        inst_staging = frame_arena.alloc_array<IrigeInstanceData>(total_entities);
        cmd_staging = frame_arena.alloc_array<DrawElementsIndirectCommand>(InstancedPass::kMeshBuckets);
        if (!inst_staging.empty() && !cmd_staging.empty()) {
            float frustum_planes[24]{};
            extract_frustum_planes(frame.view_proj, frustum_planes);
            visible_entities = irige_ecs_cull_and_pack(
                ecs_world,
                frustum_planes,
                scene.swarm().frustum_culling ? 1u : 0u,
                inst_staging.data(),
                static_cast<std::uint32_t>(inst_staging.size()),
                buckets.data(),
                static_cast<std::uint32_t>(buckets.size()));
        }
    }

    // 3. Color PBR Render Pass (offscreen FBO for Editor or direct backbuffer for Standalone)
    {
        core::ScopedProfilePass color_scope(profiler, core::ProfilePass::ColorPass);
        if (to_backbuffer) {
            active_renderer_->begin_backbuffer_pass(safe_w, safe_h);
            active_renderer_->resize(safe_w, safe_h);
            active_renderer_->begin_frame();
        } else {
            viewport_fbo_.bind();
            active_renderer_->resize(safe_w, safe_h);
            active_renderer_->begin_frame();
        }
        if (terrain_active) {
            active_renderer_->draw_terrain(frame);
            ++draw_calls;
        }
        if (visible_entities > 0 && !inst_staging.empty() && !cmd_staging.empty()) {
            draw_calls += instanced_pass_.render(
                frame,
                mesh_library_,
                std::span<const IrigeInstanceData>{inst_staging.data(), visible_entities},
                buckets,
                cmd_staging);
        }
        if (mesh_pass_.is_valid()) {
            for (const auto& node : scene.nodes()) {
                if (!node.active ||
                    (node.type != scene::NodeType::MeshInstance &&
                     node.type != scene::NodeType::CharacterBody3D)) {
                    continue;
                }
                if (const assets::GpuMeshModel* model = cached_model(node.model_cache_idx)) {
                    const std::span<const glm::mat4> skin_mats = model->is_skinned()
                        ? runtime.node_skin_matrices(node.id)
                        : std::span<const glm::mat4>{};
                    draw_calls += mesh_pass_.draw_model(
                        frame,
                        *model,
                        scene.world_matrix(node.id),
                        node.albedo_tint,
                        node.metallic_scale,
                        node.roughness_scale,
                        model->is_skinned() ? &bone_palette_ : nullptr,
                        skin_mats);
                }
            }
        }
        if (char_color_count > 0u && !char_cmd_scratch.empty()) {
            draw_calls += instanced_pass_.render_submesh(
                frame,
                mesh_library_,
                0u,
                std::span<const IrigeInstanceData>{char_color_instances.data(), char_color_count},
                char_cmd_scratch);
        }
        if (!to_backbuffer) {
            viewport_fbo_.unbind();
        }
    }

    stats.draw_calls = draw_calls;
    stats.visible_entities = visible_entities;
    stats.total_entities = total_entities;
    last_stats_ = stats;
    return stats;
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
