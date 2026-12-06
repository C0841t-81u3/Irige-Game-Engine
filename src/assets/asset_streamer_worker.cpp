#include "assets/asset_streamer.hpp"
#include "assets/asset_streamer_internal.hpp"

#include <filesystem>
#include <string>
#include <utility>

namespace irige::assets {

std::size_t AssetStreamer::pump_gpu_uploads(std::size_t max_uploads_per_frame) {
    // Fast lock-free, zero-allocation exit on steady-state idle frames
    if (max_uploads_per_frame == 0u ||
        completed_atomic_.load(std::memory_order_acquire) == 0u) {
        return 0u;
    }

    std::size_t uploaded_now = 0u;
    while (uploaded_now < max_uploads_per_frame) {
        CompletedSlot slot{};
        AssetStreamerCallbacks cb_copy{};
        rhi::TextureCompressionCaps caps_copy{};
        bool have_caps = false;

        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (comp_count_ == 0u) {
                refresh_atomics_locked();
                break;
            }
            slot = std::move(completed_queue_[comp_head_]);
            completed_queue_[comp_head_].path[0] = '\0';
            completed_queue_[comp_head_].alias_path[0] = '\0';
            completed_queue_[comp_head_].cpu_model.clear();
            completed_queue_[comp_head_].generation = 0u;
            completed_queue_[comp_head_].success = false;
            completed_queue_[comp_head_].error[0] = '\0';

            comp_head_ = (comp_head_ + 1u) % kMaxStreamingRequests;
            --comp_count_;

            cb_copy = callbacks_;
            caps_copy = compression_caps_;
            have_caps = caps_set_;
            refresh_atomics_locked();

            if (slot.generation != generation_) {
                cv_done_.notify_all();
                continue;
            }
        }

        if (!have_caps && slot.success && slot.budget.enable_compression) {
            caps_copy = rhi::probe_texture_compression_caps();
            std::lock_guard<std::mutex> lock(mutex_);
            if (!caps_set_) {
                compression_caps_ = caps_copy;
                caps_set_ = true;
            } else {
                caps_copy = compression_caps_;
            }
        }

        GpuMeshModel gpu_model;
        std::string upload_err;
        bool final_ok = slot.success;
        std::string_view err_view(slot.error);
        if (final_ok) {
            final_ok = GltfImporter::upload_cpu_model(
                slot.cpu_model, gpu_model, upload_err, slot.budget, &caps_copy);
            err_view = upload_err;
        }
        slot.cpu_model.clear();

        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (final_ok) {
                update_status_locked(slot.path, slot.alias_path, StreamStatus::Uploaded, {});
                uploaded_atomic_.fetch_add(1u, std::memory_order_relaxed);
                if (cb_copy.on_model_ready == nullptr) {
                    UploadedSlot* dst = nullptr;
                    for (auto& up : uploaded_slots_) {
                        if (up.occupied && std::string_view(up.path) == std::string_view(slot.path)) {
                            dst = &up;
                            break;
                        }
                        if (!up.occupied && dst == nullptr) {
                            dst = &up;
                        }
                    }
                    if (dst) {
                        dst->occupied = true;
                        detail::copy_cstr(dst->path, sizeof(dst->path), slot.path);
                        detail::copy_cstr(dst->alias_path, sizeof(dst->alias_path), slot.alias_path);
                        dst->model = std::move(gpu_model);
                    }
                }
            } else {
                update_status_locked(slot.path, slot.alias_path, StreamStatus::Failed, err_view);
                failed_atomic_.fetch_add(1u, std::memory_order_relaxed);
            }
            cv_done_.notify_all();
        }

        if (cb_copy.on_model_ready) {
            cb_copy.on_model_ready(
                cb_copy.user_data,
                std::string_view(slot.path),
                std::move(gpu_model),
                final_ok,
                err_view);
        }

        if (final_ok) {
            ++uploaded_now;
        }
    }

    return uploaded_now;
}

std::size_t AssetStreamer::flush_pending() {
    std::size_t total_uploaded = 0u;
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_done_.wait(lock, [this]() noexcept {
                return stop_requested_ || (req_count_ == 0u && !is_decoding_);
            });
            if (stop_requested_ || (req_count_ == 0u && !is_decoding_ && comp_count_ == 0u)) {
                break;
            }
        }
        total_uploaded += pump_gpu_uploads(kMaxStreamingRequests);
    }
    return total_uploaded;
}

void AssetStreamer::worker_loop() {
    for (;;) {
        RequestSlot req{};
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this]() noexcept {
                return stop_requested_ || req_count_ > 0u;
            });
            if (stop_requested_) {
                break;
            }
            req = request_queue_[req_head_];
            request_queue_[req_head_].path[0] = '\0';
            request_queue_[req_head_].alias_path[0] = '\0';
            request_queue_[req_head_].generation = 0u;
            req_head_ = (req_head_ + 1u) % kMaxStreamingRequests;
            --req_count_;

            detail::copy_cstr(decoding_path_, sizeof(decoding_path_), req.path);
            detail::copy_cstr(decoding_alias_, sizeof(decoding_alias_), req.alias_path);
            decoding_gen_ = req.generation;
            is_decoding_ = true;
            refresh_atomics_locked();
        }

        // Pure CPU decode off the main thread (ZERO OpenGL calls)
        CpuMeshModel cpu_model;
        std::string decode_err;
        const int max_dim = rhi::max_texture_dimension_for_quality(req.budget.quality);
        const bool ok = GltfImporter::load_cpu_model(
            std::filesystem::path(req.path),
            cpu_model,
            decode_err,
            max_dim);

        {
            std::lock_guard<std::mutex> lock(mutex_);
            is_decoding_ = false;
            decoding_gen_ = 0u;
            decoding_path_[0] = '\0';
            decoding_alias_[0] = '\0';

            if (!stop_requested_ && req.generation == generation_) {
                if (comp_count_ < kMaxStreamingRequests) {
                    const std::size_t tail = (comp_head_ + comp_count_) % kMaxStreamingRequests;
                    CompletedSlot& out = completed_queue_[tail];
                    detail::copy_cstr(out.path, sizeof(out.path), req.path);
                    detail::copy_cstr(out.alias_path, sizeof(out.alias_path), req.alias_path);
                    out.cpu_model = std::move(cpu_model);
                    out.budget = req.budget;
                    out.generation = req.generation;
                    out.success = ok;
                    detail::copy_cstr(out.error, sizeof(out.error), decode_err);
                    ++comp_count_;
                    update_status_locked(
                        req.path,
                        req.alias_path,
                        ok ? StreamStatus::Decoded : StreamStatus::Failed,
                        decode_err);
                } else {
                    update_status_locked(
                        req.path,
                        req.alias_path,
                        StreamStatus::Failed,
                        "Completed streaming queue full");
                }
            }
            refresh_atomics_locked();
            cv_done_.notify_all();
        }
    }
}

}  // namespace irige::assets
