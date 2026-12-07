#include "rhi/render_pipeline.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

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

}  // namespace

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

bool RenderPipeline::invalidate_model_cache(
    std::string_view raw_path,
    runtime::EngineRuntime* runtime) {
    if (raw_path.empty()) {
        return false;
    }
    const std::string resolved = runtime::EngineRuntime::resolve_asset_file(
        exe_dir_, project_root_, engine_root_, raw_path);

    bool invalidated = false;
    for (std::size_t i = 0; i < kMaxModelAssets; ++i) {
        auto& slot = model_cache_[i];
        if (!slot.loaded) {
            continue;
        }
        if (std::string_view(slot.path) == resolved ||
            std::string_view(slot.path) == raw_path ||
            std::string_view(slot.alias_path) == raw_path) {
            slot.model.destroy();
            slot.path[0] = '\0';
            slot.alias_path[0] = '\0';
            slot.loaded = false;
            invalidated = true;

            if (runtime != nullptr) {
                for (scene::SceneNode& scene_node : runtime->scene().nodes()) {
                    if (scene_node.model_cache_idx == static_cast<int>(i)) {
                        scene_node.model_cache_idx = -1;
                        runtime->sync_node_animation(scene_node);
                    }
                }
            }
        }
    }
    return invalidated;
}

bool RenderPipeline::invalidate_and_reload_model_async(
    scene::SceneNode& node,
    std::string_view raw_path,
    runtime::EngineRuntime* runtime) {
    (void)invalidate_model_cache(raw_path, runtime);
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
    node.model_cache_idx = -1;
    if (runtime) {
        runtime->mark_colliders_dirty();
        runtime->sync_node_animation(node);
    }

    const std::string resolved = runtime::EngineRuntime::resolve_asset_file(
        exe_dir_, project_root_, engine_root_, raw_path);
    const bool queued = asset_streamer_.request_model(resolved, texture_budget_, raw_path, true);
    if (!queued) {
        log_message(IRIGE_LOG_ERROR, "[Streaming] Forced reload failed: queue full or path invalid");
        return false;
    }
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
    total += sky_pass_.vram_bytes();
    total += ibl_pass_.vram_bytes();
    total += instanced_pass_.vram_bytes();
    total += gpu_cull_pass_.vram_bytes();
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

}  // namespace irige::rhi
