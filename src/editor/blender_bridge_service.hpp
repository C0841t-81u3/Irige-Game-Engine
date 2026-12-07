#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string_view>
#include <glm/glm.hpp>

#include "core/service_registry.hpp"
#include "scene/scene.hpp"

namespace irige::editor {

struct EditorContext;

enum class BridgeAction : std::uint8_t {
    None = 0,
    SyncModel,
    SyncScene,
};

struct BridgeSyncNode {
    char node_name[scene::kMaxNodeNameLen]{};
    char asset_path[scene::kMaxScriptPathLen]{};
    glm::vec3 position{0.0f};
    glm::vec3 rotation_deg{0.0f};
    glm::vec3 scale{1.0f};
    bool has_position{false};
    bool has_rotation{false};
    bool has_scale{false};
};

struct BridgeSyncPacket {
    static constexpr std::size_t kMaxNodes = 32u;

    std::uint64_t seq{0u};
    BridgeAction action{BridgeAction::None};
    std::array<BridgeSyncNode, kMaxNodes> nodes{};
    std::size_t node_count{0u};
};

/// Editor-only live-sync service polling `<project>/.irige_bridge/sync_manifest.txt`.
/// Uses pre-allocated fixed buffers and `last_write_time` + `file_size` checks so
/// steady-state idle polling executes strictly zero C++ `operator new` allocations.
class BlenderBridgeService {
public:
    static constexpr double kDefaultPollIntervalSec = 0.25;
    static constexpr std::size_t kManifestBufferBytes = 16384u;

    BlenderBridgeService() noexcept = default;
    ~BlenderBridgeService() { shutdown(); }

    BlenderBridgeService(const BlenderBridgeService&) = delete;
    BlenderBridgeService& operator=(const BlenderBridgeService&) = delete;

    void configure(const std::filesystem::path& project_root);
    void register_service(core::EngineServiceRegistry& registry) noexcept;
    void shutdown() noexcept;

    void set_watching(bool watching) noexcept { watching_ = watching; }
    [[nodiscard]] bool is_watching() const noexcept { return watching_; }

    void set_poll_interval(double interval_sec) noexcept {
        poll_interval_sec_ = (interval_sec > 0.01) ? interval_sec : 0.01;
    }
    [[nodiscard]] double poll_interval() const noexcept { return poll_interval_sec_; }

    [[nodiscard]] std::uint64_t last_applied_seq() const noexcept { return last_applied_seq_; }
    [[nodiscard]] std::uint64_t total_syncs() const noexcept { return total_syncs_; }
    [[nodiscard]] const std::filesystem::path& manifest_path() const noexcept { return manifest_path_; }

    /// Throttled directory/manifest poll called once per editor tick. Returns true if a new sync applied.
    bool poll(double dt, EditorContext& ctx);

    /// Pure key-value manifest parser (supports single-packet `sync_model` and `[node]` `sync_scene`).
    [[nodiscard]] static bool parse_manifest(std::string_view text, BridgeSyncPacket& out_packet) noexcept;

    /// Applies a validated sync packet directly to `ctx` (updates/spawns nodes, reloads GLB, records Undo).
    bool apply_packet(const BridgeSyncPacket& packet, EditorContext& ctx);

private:
    std::filesystem::path project_root_{};
    std::filesystem::path manifest_path_{};
    std::filesystem::file_time_type last_mtime_{};
    std::uintmax_t last_file_size_{0u};
    bool has_mtime_{false};

    bool watching_{true};
    double poll_interval_sec_{kDefaultPollIntervalSec};
    double poll_accum_sec_{0.0};
    std::uint64_t last_applied_seq_{0u};
    std::uint64_t total_syncs_{0u};

    std::array<char, kManifestBufferBytes> read_buf_{};
    BridgeSyncPacket parsed_packet_{};

    core::EngineServiceRegistry* bound_registry_{nullptr};
    core::ServiceAdapter<BlenderBridgeService, &BlenderBridgeService::shutdown> service_adapter_{};
};

}  // namespace irige::editor
