#include "assets/asset_streamer.hpp"
#include "assets/asset_streamer_internal.hpp"

namespace irige::assets {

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
    detail::copy_cstr(target->path, sizeof(target->path), path);
    if (!alias_path.empty()) {
        detail::copy_cstr(target->alias_path, sizeof(target->alias_path), alias_path);
    } else if (std::string_view(target->alias_path) == path) {
        target->alias_path[0] = '\0';
    }
    target->status = status;
    detail::copy_cstr(target->error, sizeof(target->error), error);
    target->sequence = status_seq_++;
}

bool AssetStreamer::is_in_flight_locked(std::string_view path) const noexcept {
    if (is_decoding_ && decoding_gen_ == generation_ &&
        detail::match_slot_path(decoding_path_, decoding_alias_, path)) {
        return true;
    }
    for (std::size_t i = 0u; i < req_count_; ++i) {
        const std::size_t idx = (req_head_ + i) % kMaxStreamingRequests;
        const auto& slot = request_queue_[idx];
        if (slot.generation == generation_ &&
            detail::match_slot_path(slot.path, slot.alias_path, path)) {
            return true;
        }
    }
    for (std::size_t i = 0u; i < comp_count_; ++i) {
        const std::size_t idx = (comp_head_ + i) % kMaxStreamingRequests;
        const auto& slot = completed_queue_[idx];
        if (slot.generation == generation_ &&
            detail::match_slot_path(slot.path, slot.alias_path, path)) {
            return true;
        }
    }
    return false;
}

bool AssetStreamer::is_uploaded_internal_locked(std::string_view path) const noexcept {
    for (const auto& up : uploaded_slots_) {
        if (up.occupied && detail::match_slot_path(up.path, up.alias_path, path)) {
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
        detail::copy_cstr(slot.path, sizeof(slot.path), path);
        detail::copy_cstr(slot.alias_path, sizeof(slot.alias_path), alias_path);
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

StreamStatus AssetStreamer::query_status(std::string_view path) const noexcept {
    if (path.empty()) {
        return StreamStatus::Idle;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& rec : status_records_) {
        if (rec.occupied && detail::match_slot_path(rec.path, rec.alias_path, path)) {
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
        if (rec.occupied && detail::match_slot_path(rec.path, rec.alias_path, path)) {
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
        if (rec.occupied && detail::match_slot_path(rec.path, rec.alias_path, path)) {
            detail::copy_cstr(dst, cap, rec.error);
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
        if (up.occupied && detail::match_slot_path(up.path, up.alias_path, path)) {
            return &up.model;
        }
    }
    return nullptr;
}

}  // namespace irige::assets
