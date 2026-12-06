#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string_view>

#include "irige/script_api.h"
#include "scene/scene.hpp"

namespace irige::scripting {

enum class ScriptStatus : std::uint8_t {
    Unloaded = 0,
    Loaded,
    Running,
    Paused,
    Error,
};

[[nodiscard]] const char* script_status_label(ScriptStatus status) noexcept;

struct ScriptSlotInfo {
    ScriptStatus status{ScriptStatus::Unloaded};
    std::string_view script_name;
    std::string_view detail;
    std::uint64_t generation{0};
};

/// Cross-platform native shared-library host supporting live shadow-copied hot reloading.
class NativeScriptHost {
public:
    NativeScriptHost() noexcept = default;
    ~NativeScriptHost();

    NativeScriptHost(const NativeScriptHost&) = delete;
    NativeScriptHost& operator=(const NativeScriptHost&) = delete;

    void init(const IrigeEngineAPI& api, const std::filesystem::path& base_dir);
    void shutdown() noexcept;

    bool sync_node(
        scene::NodeId node_id,
        std::string_view raw_path,
        bool enabled,
        bool call_ready,
        bool node_active = true);
    void set_node_active(scene::NodeId node_id, bool active, bool sim_running, bool sim_paused);
    void unload_node(scene::NodeId node_id) noexcept;
    void prune_missing_nodes(const scene::Scene& scene) noexcept;

    [[nodiscard]] bool can_resolve(std::string_view raw_path) const;

    static bool resolve_library_path(
        std::string_view raw_path,
        const std::filesystem::path& base_dir,
        std::filesystem::path& out_path);

    void start_all(const scene::Scene& scene);
    void pause_all() noexcept;
    void resume_all() noexcept;
    void stop_all() noexcept;
    void reload_all(const scene::Scene& scene, bool sim_running, bool sim_paused);

    /// Invokes `on_update(dt)` for every active running script slot with zero heap allocations.
    void update_all(float dt) noexcept;

    [[nodiscard]] ScriptSlotInfo query_slot(scene::NodeId node_id) const noexcept;

private:
    struct ScriptSlot {
        scene::NodeId node_id{scene::kInvalidNodeId};
        char source_path[scene::kMaxScriptPathLen]{};
        std::filesystem::path shadow_path{};
        char script_name[64]{};
        char status_detail[256]{};
        void* library_handle{nullptr};
        const IrigeScriptVTable* vtable{nullptr};
        void* script_state{nullptr};
        bool ready_called{false};
        bool node_active{true};
        ScriptStatus status{ScriptStatus::Unloaded};
        std::uint64_t generation{0};
    };

    ScriptSlot* find_slot(scene::NodeId node_id) noexcept;
    const ScriptSlot* find_slot(scene::NodeId node_id) const noexcept;
    ScriptSlot* find_or_alloc_slot(scene::NodeId node_id) noexcept;

    bool load_slot(
        ScriptSlot& slot,
        std::string_view raw_path,
        bool call_ready,
        ScriptStatus target_status,
        bool node_active);
    void release_slot(ScriptSlot& slot) noexcept;
    bool resolve_library_path(std::string_view raw_path, std::filesystem::path& out_path) const;

    void emit_log(IrigeLogLevel level, const char* msg) const noexcept;

    IrigeEngineAPI api_{};
    std::filesystem::path base_dir_{};
    std::filesystem::path shadow_dir_{};
    std::array<ScriptSlot, scene::kMaxSceneNodes> slots_{};
    std::uint64_t generation_counter_{0};
};

}  // namespace irige::scripting
