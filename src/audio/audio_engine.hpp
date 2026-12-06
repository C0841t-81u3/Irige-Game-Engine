#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <glm/glm.hpp>

#include "irige/script_api.h"
#include "scene/scene.hpp"

namespace irige::audio {

inline constexpr std::size_t kMaxAudioSources = 64;

struct AudioEngineInitDesc {
    bool force_null_backend{false};
    void* log_user_data{nullptr};
    void (*log_fn)(void* user, IrigeLogLevel level, const char* msg) noexcept{nullptr};
};

/// UI-free, zero-per-frame-allocation 3D spatial audio engine backed by `miniaudio`.
/// Uses fixed-capacity sound slots (`kMaxAudioSources`) bound to `AudioSource3D` scene nodes
/// and gracefully falls back to `MA_BACKEND_NULL` when audio hardware is unavailable.
class AudioEngine {
public:
    AudioEngine() noexcept;
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    bool init(const AudioEngineInitDesc& desc = {});
    void shutdown() noexcept;

    [[nodiscard]] bool is_initialized() const noexcept;
    [[nodiscard]] bool is_null_backend() const noexcept;

    void set_master_volume(float volume) noexcept;
    [[nodiscard]] float master_volume() const noexcept;
    void set_muted(bool muted) noexcept;
    [[nodiscard]] bool is_muted() const noexcept;

    /// Loads or updates the cached decoded audio resource for `node`.
    /// Intended for scene load, import, or explicit user edits — never called per frame.
    bool sync_node_source(const scene::SceneNode& node, std::string_view resolved_path);

    /// Uninitializes slots whose node IDs no longer exist or are no longer `AudioSource3D`.
    void prune_missing_nodes(const scene::Scene& scene) noexcept;
    void clear_sources() noexcept;

    bool play_node(scene::NodeId node_id) noexcept;
    bool pause_node(scene::NodeId node_id) noexcept;
    bool stop_node(scene::NodeId node_id) noexcept;
    bool set_node_volume(scene::NodeId node_id, float volume) noexcept;

    /// Play / Pause / Stop lifecycle synchronization driven by `EngineRuntime`.
    void start_autoplay(const scene::Scene& scene) noexcept;
    void pause_all() noexcept;
    void resume_all() noexcept;
    void stop_all() noexcept;

    /// Updates 3D listener pose and per-source spatial transforms/parameters (0 heap allocations).
    void update(
        const scene::Scene& scene,
        const glm::vec3& listener_pos,
        const glm::vec3& listener_fwd,
        const glm::vec3& listener_up) noexcept;

    [[nodiscard]] bool is_node_playing(scene::NodeId node_id) const noexcept;
    [[nodiscard]] bool is_node_loaded(scene::NodeId node_id) const noexcept;
    [[nodiscard]] bool is_node_failed(scene::NodeId node_id) const noexcept;
    [[nodiscard]] std::size_t loaded_source_count() const noexcept;
    [[nodiscard]] std::size_t playing_source_count() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_{};
};

}  // namespace irige::audio
