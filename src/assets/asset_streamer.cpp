#include "assets/asset_streamer.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <string>
#include <utility>

namespace irige::assets {

namespace {

void copy_cstr(char* dst, std::size_t cap, std::string_view src) noexcept {
    if (cap == 0u) {
        return;
    }
    const std::size_t n = std::min(src.size(), cap - 1u);
    if (n > 0u) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

bool match_slot_path(
    const char* slot_path,
    const char* slot_alias,
    std::string_view query) noexcept {
    if (query.empty()) {
        return false;
    }
    if (slot_path && slot_path[0] != '\0' && std::string_view(slot_path) == query) {
        return true;
    }
    if (slot_alias && slot_alias[0] != '\0' && std::string_view(slot_alias) == query) {
        return true;
    }
    return false;
}

}  // namespace

AssetStreamer::AssetStreamer() {
    start();
}

AssetStreamer::~AssetStreamer() {
    shutdown();
}

void AssetStreamer::start() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (running_.load(std::memory_order_acquire) && worker_thread_.joinable()) {
        return;
    }
    if (worker_thread_.joinable()) {
        worker_thread_.join();
    }
    stop_requested_ = false;
    running_.store(true, std::memory_order_release);
    worker_thread_ = std::thread(&AssetStreamer::worker_loop, this);
}

void AssetStreamer::shutdown() noexcept {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_requested_ = true;
        req_head_ = 0u;
        req_count_ = 0u;
    }
    cv_.notify_all();
    cv_done_.notify_all();

    if (worker_thread_.joinable()) {
        worker_thread_.join();
    }

    std::lock_guard<std::mutex> lock(mutex_);
    running_.store(false, std::memory_order_release);
    is_decoding_ = false;
    decoding_gen_ = 0u;
    decoding_path_[0] = '\0';
    decoding_alias_[0] = '\0';

    for (auto& slot : request_queue_) {
        slot.path[0] = '\0';
        slot.alias_path[0] = '\0';
        slot.generation = 0u;
    }
    for (auto& slot : completed_queue_) {
        slot.path[0] = '\0';
        slot.alias_path[0] = '\0';
        slot.cpu_model.clear();
        slot.generation = 0u;
        slot.success = false;
        slot.error[0] = '\0';
    }
    comp_head_ = 0u;
    comp_count_ = 0u;

    for (auto& rec : status_records_) {
        rec = StatusRecord{};
    }
    for (auto& up : uploaded_slots_) {
        up.model.destroy();
        up.path[0] = '\0';
        up.alias_path[0] = '\0';
        up.occupied = false;
    }
    refresh_atomics_locked();
}

void AssetStreamer::clear_requests() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    ++generation_;
    req_head_ = 0u;
    req_count_ = 0u;
    for (auto& slot : request_queue_) {
        slot.path[0] = '\0';
        slot.alias_path[0] = '\0';
        slot.generation = 0u;
    }
    for (auto& slot : completed_queue_) {
        slot.path[0] = '\0';
        slot.alias_path[0] = '\0';
        slot.cpu_model.clear();
        slot.generation = 0u;
        slot.success = false;
        slot.error[0] = '\0';
    }
    comp_head_ = 0u;
    comp_count_ = 0u;
    for (auto& rec : status_records_) {
        rec = StatusRecord{};
    }
    for (auto& up : uploaded_slots_) {
        up.model.destroy();
        up.path[0] = '\0';
        up.alias_path[0] = '\0';
        up.occupied = false;
    }
    refresh_atomics_locked();
}

void AssetStreamer::clear_uploaded() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& up : uploaded_slots_) {
        up.model.destroy();
        up.path[0] = '\0';
        up.alias_path[0] = '\0';
        up.occupied = false;
    }
}

void AssetStreamer::set_callbacks(const AssetStreamerCallbacks& callbacks) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    callbacks_ = callbacks;
}

void AssetStreamer::set_compression_caps(const rhi::TextureCompressionCaps& caps) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    compression_caps_ = caps;
    caps_set_ = true;
}

void AssetStreamer::refresh_atomics_locked() noexcept {
    const std::size_t active_decode =
        (is_decoding_ && decoding_gen_ == generation_) ? 1u : 0u;
    completed_atomic_.store(comp_count_, std::memory_order_release);
    pending_atomic_.store(req_count_ + active_decode + comp_count_, std::memory_order_release);
}

void AssetStreamer::update_status_locked(
    std::string_view path,
    std::string_view alias_path,
    StreamStatus status,
    std::string_view error) noexcept {
    StatusRecord* target = nullptr;
    StatusRecord* oldest = &status_records_[0];

    for (auto& rec : status_records_) {
        if (rec.occupied && std::string_view(rec.path) == path) {
            target = &rec;
            break;
        }
        if (!rec.occupied && target == nullptr) {
            target = &rec;
        }
        if (rec.sequence < oldest->sequence) {
            oldest = &rec;
        }
    }
    if (!target) {
        target = oldest;
    }
    target->occupied = true;
    copy_cstr(target->path, sizeof(target->path), path);
    if (!alias_path.empty()) {
        copy_cstr(target->alias_path, sizeof(target->alias_path), alias_path);
    } else if (std::string_view(target->alias_path) == path) {
        target->alias_path[0] = '\0';
    }
    target->status = status;
    copy_cstr(target->error, sizeof(target->error), error);
    target->sequence = status_seq_++;
}

bool AssetStreamer::is_in_flight_locked(std::string_view path) const noexcept {
    if (is_decoding_ && decoding_gen_ == generation_ &&
        match_slot_path(decoding_path_, decoding_alias_, path)) {
        return true;
    }
    for (std::size_t i = 0u; i < req_count_; ++i) {
        const std::size_t idx = (req_head_ + i) % kMaxStreamingRequests;
        const auto& slot = request_queue_[idx];
        if (slot.generation == generation_ && match_slot_path(slot.path, slot.alias_path, path)) {
            return true;
        }
    }
    for (std::size_t i = 0u; i < comp_count_; ++i) {
        const std::size_t idx = (comp_head_ + i) % kMaxStreamingRequests;
        const auto& slot = completed_queue_[idx];
        if (slot.generation == generation_ && match_slot_path(slot.path, slot.alias_path, path)) {
            return true;
        }
    }
    return false;
}

bool AssetStreamer::is_uploaded_internal_locked(std::string_view path) const noexcept {
    for (const auto& up : uploaded_slots_) {
        if (up.occupied && match_slot_path(up.path, up.alias_path, path)) {
            return true;
        }
    }
    return false;
}

bool AssetStreamer::request_model(
    std::string_view path,
    const rhi::TextureBudgetConfig& budget,
    std::string_view alias_path,
    bool force_reload) {
    if (path.empty() || path.size() >= kMaxPathLen || alias_path.size() >= kMaxPathLen) {
        return false;
    }

    AssetStreamerCallbacks cb_copy{};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_.load(std::memory_order_acquire) || stop_requested_) {
            return false;
        }
        cb_copy = callbacks_;
        if (is_in_flight_locked(path)) {
            return true;
        }
        if (!force_reload && cb_copy.on_model_ready == nullptr && is_uploaded_internal_locked(path)) {
            return true;
        }
    }

    if (!force_reload && cb_copy.is_path_cached &&
        cb_copy.is_path_cached(cb_copy.user_data, path)) {
        return true;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_.load(std::memory_order_acquire) || stop_requested_) {
            return false;
        }
        if (is_in_flight_locked(path)) {
            return true;
        }
        if (req_count_ >= kMaxStreamingRequests) {
            return false;
        }

        const std::size_t tail = (req_head_ + req_count_) % kMaxStreamingRequests;
        RequestSlot& slot = request_queue_[tail];
        copy_cstr(slot.path, sizeof(slot.path), path);
        copy_cstr(slot.alias_path, sizeof(slot.alias_path), alias_path);
        slot.budget = budget;
        slot.generation = generation_;
        ++req_count_;

        update_status_locked(path, alias_path, StreamStatus::Pending, {});
        enqueued_atomic_.fetch_add(1u, std::memory_order_relaxed);
        refresh_atomics_locked();
    }

    cv_.notify_one();
    return true;
}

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
                        copy_cstr(dst->path, sizeof(dst->path), slot.path);
                        copy_cstr(dst->alias_path, sizeof(dst->alias_path), slot.alias_path);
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

StreamStatus AssetStreamer::query_status(std::string_view path) const noexcept {
    if (path.empty()) {
        return StreamStatus::Idle;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& rec : status_records_) {
        if (rec.occupied && match_slot_path(rec.path, rec.alias_path, path)) {
            return rec.status;
        }
    }
    return StreamStatus::Idle;
}

std::string_view AssetStreamer::query_error(std::string_view path) const noexcept {
    if (path.empty()) {
        return {};
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& rec : status_records_) {
        if (rec.occupied && match_slot_path(rec.path, rec.alias_path, path)) {
            return std::string_view(rec.error);
        }
    }
    return {};
}

bool AssetStreamer::copy_error(std::string_view path, char* dst, std::size_t cap) const noexcept {
    if (!dst || cap == 0u) {
        return false;
    }
    dst[0] = '\0';
    if (path.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& rec : status_records_) {
        if (rec.occupied && match_slot_path(rec.path, rec.alias_path, path)) {
            copy_cstr(dst, cap, rec.error);
            return rec.error[0] != '\0';
        }
    }
    return false;
}

const GpuMeshModel* AssetStreamer::find_uploaded_model(std::string_view path) const noexcept {
    if (path.empty()) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& up : uploaded_slots_) {
        if (up.occupied && match_slot_path(up.path, up.alias_path, path)) {
            return &up.model;
        }
    }
    return nullptr;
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

            copy_cstr(decoding_path_, sizeof(decoding_path_), req.path);
            copy_cstr(decoding_alias_, sizeof(decoding_alias_), req.alias_path);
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
                    copy_cstr(out.path, sizeof(out.path), req.path);
                    copy_cstr(out.alias_path, sizeof(out.alias_path), req.alias_path);
                    out.cpu_model = std::move(cpu_model);
                    out.budget = req.budget;
                    out.generation = req.generation;
                    out.success = ok;
                    copy_cstr(out.error, sizeof(out.error), decode_err);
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
