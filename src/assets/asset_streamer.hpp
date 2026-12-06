#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <thread>

#include "assets/gltf_importer.hpp"
#include "rhi/texture.hpp"

namespace irige::assets {

inline constexpr std::size_t kMaxStreamingRequests = 64u;

/// Lifecycle state for an asset path tracked by `AssetStreamer`.
enum class StreamStatus : std::uint8_t {
    Idle = 0,
    Pending,
    Decoded,
    Uploaded,
    Failed,
};

/// Zero-allocation C-style callback hooks connecting `AssetStreamer` to `RenderPipeline`.
struct AssetStreamerCallbacks {
    void* user_data{nullptr};
    bool (*is_path_cached)(void* user, std::string_view path) noexcept{nullptr};
    void (*on_model_ready)(
        void* user,
        std::string_view path,
        GpuMeshModel&& model,
        bool success,
        std::string_view error) noexcept{nullptr};
};

/// Persistent OOP background asset streamer decoding glTF/GLB assets on a dedicated
/// worker thread and throttling main-thread OpenGL uploads via fixed-capacity queues.
class AssetStreamer {
public:
    static constexpr std::size_t kMaxPathLen = 512u;
    static constexpr std::size_t kMaxErrorLen = 256u;

    AssetStreamer();
    ~AssetStreamer();

    AssetStreamer(const AssetStreamer&) = delete;
    AssetStreamer& operator=(const AssetStreamer&) = delete;

    /// Ensures the persistent background worker thread is running.
    void start();

    /// Signals shutdown, joins the worker thread cleanly, and frees queued resources.
    void shutdown() noexcept;

    /// Discards queued/in-flight requests (e.g. on scene/project switch) without stopping the worker.
    void clear_requests() noexcept;

    /// Releases any internally stored uploaded GPU models (when `on_model_ready` is unset).
    void clear_uploaded() noexcept;

    void set_callbacks(const AssetStreamerCallbacks& callbacks) noexcept;
    void set_compression_caps(const rhi::TextureCompressionCaps& caps) noexcept;

    /// Enqueues `path` for background CPU decoding if not already cached or in-flight.
    /// Returns `true` if queued or deduplicated; `false` if invalid path or queue full.
    bool request_model(
        std::string_view path,
        const rhi::TextureBudgetConfig& budget = {},
        std::string_view alias_path = {},
        bool force_reload = false);

    /// Pops up to `max_uploads_per_frame` decoded models and uploads them on the calling GL thread.
    /// Returns immediately with 0 heap allocations when the completed queue is empty.
    std::size_t pump_gpu_uploads(std::size_t max_uploads_per_frame = 1u);

    /// Deterministically waits for all pending CPU decodes and uploads them to GPU.
    std::size_t flush_pending();

    [[nodiscard]] bool is_running() const noexcept { return running_.load(std::memory_order_acquire); }
    [[nodiscard]] std::size_t pending_count() const noexcept {
        return pending_atomic_.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::size_t ready_upload_count() const noexcept {
        return completed_atomic_.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::size_t uploaded_count() const noexcept {
        return uploaded_atomic_.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::size_t failed_count() const noexcept {
        return failed_atomic_.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::size_t total_requests_enqueued() const noexcept {
        return enqueued_atomic_.load(std::memory_order_acquire);
    }

    [[nodiscard]] StreamStatus query_status(std::string_view path) const noexcept;
    [[nodiscard]] std::string_view query_error(std::string_view path) const noexcept;
    [[nodiscard]] bool copy_error(std::string_view path, char* dst, std::size_t cap) const noexcept;
    [[nodiscard]] const GpuMeshModel* find_uploaded_model(std::string_view path) const noexcept;

private:
    struct RequestSlot {
        char path[kMaxPathLen]{};
        char alias_path[kMaxPathLen]{};
        rhi::TextureBudgetConfig budget{};
        std::uint64_t generation{0};
    };

    struct CompletedSlot {
        char path[kMaxPathLen]{};
        char alias_path[kMaxPathLen]{};
        CpuMeshModel cpu_model{};
        rhi::TextureBudgetConfig budget{};
        std::uint64_t generation{0};
        bool success{false};
        char error[kMaxErrorLen]{};
    };

    struct StatusRecord {
        char path[kMaxPathLen]{};
        char alias_path[kMaxPathLen]{};
        StreamStatus status{StreamStatus::Idle};
        char error[kMaxErrorLen]{};
        std::uint64_t sequence{0};
        bool occupied{false};
    };

    struct UploadedSlot {
        char path[kMaxPathLen]{};
        char alias_path[kMaxPathLen]{};
        GpuMeshModel model{};
        bool occupied{false};
    };

    void worker_loop();
    void update_status_locked(
        std::string_view path,
        std::string_view alias_path,
        StreamStatus status,
        std::string_view error) noexcept;
    void refresh_atomics_locked() noexcept;
    [[nodiscard]] bool is_in_flight_locked(std::string_view path) const noexcept;
    [[nodiscard]] bool is_uploaded_internal_locked(std::string_view path) const noexcept;

    mutable std::mutex mutex_{};
    std::condition_variable cv_{};
    std::condition_variable cv_done_{};
    std::thread worker_thread_{};

    std::array<RequestSlot, kMaxStreamingRequests> request_queue_{};
    std::size_t req_head_{0u};
    std::size_t req_count_{0u};

    std::array<CompletedSlot, kMaxStreamingRequests> completed_queue_{};
    std::size_t comp_head_{0u};
    std::size_t comp_count_{0u};

    std::array<StatusRecord, kMaxStreamingRequests> status_records_{};
    std::uint64_t status_seq_{1u};

    std::array<UploadedSlot, kMaxStreamingRequests> uploaded_slots_{};

    char decoding_path_[kMaxPathLen]{};
    char decoding_alias_[kMaxPathLen]{};
    std::uint64_t decoding_gen_{0u};
    bool is_decoding_{false};
    bool stop_requested_{false};
    std::uint64_t generation_{1u};

    AssetStreamerCallbacks callbacks_{};
    rhi::TextureCompressionCaps compression_caps_{};
    bool caps_set_{false};

    std::atomic<bool> running_{false};
    std::atomic<std::size_t> pending_atomic_{0u};
    std::atomic<std::size_t> completed_atomic_{0u};
    std::atomic<std::size_t> uploaded_atomic_{0u};
    std::atomic<std::size_t> failed_atomic_{0u};
    std::atomic<std::size_t> enqueued_atomic_{0u};
};

}  // namespace irige::assets
