#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <glm/glm.hpp>

#include "irige/c_api.h"
#include "rhi/renderer.hpp"
#include "scene/camera.hpp"

namespace irige::scene {

using NodeId = std::uint64_t;
inline constexpr NodeId kInvalidNodeId = 0;
inline constexpr std::size_t kMaxSceneNodes = 128;
inline constexpr std::size_t kMaxNodeNameLen = 64;
inline constexpr std::size_t kMaxScriptPathLen = 512;

enum class NodeType : std::uint8_t {
    Empty = 0,
    Root,
    Camera,
    DirectionalLight,
    Terrain,
    EntitySwarm,
    MeshInstance,
    CharacterBody3D,
    AudioSource3D,
};

[[nodiscard]] const char* node_type_label(NodeType type) noexcept;

struct Transform {
    glm::vec3 position{0.0f, 0.0f, 0.0f};
    glm::vec3 rotation_deg{0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f, 1.0f, 1.0f};

    [[nodiscard]] glm::mat4 matrix() const noexcept;
    [[nodiscard]] static Transform from_matrix(const glm::mat4& m) noexcept;
};

struct CharacterSettings {
    float capsule_radius{0.42f};
    float capsule_height{1.80f};
    float move_speed{7.0f};
    float sprint_speed{12.0f};
    float jump_velocity{8.5f};
    float gravity{22.0f};
    float max_slope_deg{45.0f};

    bool follow_camera{true};
    float arm_length{6.0f};
    float pivot_height{1.5f};
    float shoulder_offset{0.45f};
    float lag_speed{12.0f};
};

struct AudioSourceSettings {
    char audio_path[kMaxScriptPathLen]{};
    float volume{1.0f};
    float pitch{1.0f};
    float min_distance{2.0f};
    float max_distance{45.0f};
    bool spatialized{true};
    bool looping{false};
    bool autoplay{false};
};

struct AnimationSettings {
    std::int32_t clip_index{0};
    float playback_speed{1.0f};
    float crossfade_duration{0.20f};
    bool looping{true};
    bool playing{true};
};

struct SceneNode {
    NodeId id{kInvalidNodeId};
    NodeId parent_id{kInvalidNodeId};
    NodeType type{NodeType::Empty};
    bool active{true};
    char name[kMaxNodeNameLen]{};
    Transform transform{};
    char script_path[kMaxScriptPathLen]{};
    bool script_enabled{true};

    // MeshInstance (glTF 2.0 / PBR) properties
    char asset_path[kMaxScriptPathLen]{};
    glm::vec3 albedo_tint{1.0f, 1.0f, 1.0f};
    float metallic_scale{1.0f};
    float roughness_scale{1.0f};
    bool cast_shadows{true};
    int model_cache_idx{-1};

    // CharacterBody3D physics & third-person Spring-Arm camera settings/state
    CharacterSettings character{};
    IrigeCharacterState character_state{};

    // AudioSource3D settings
    AudioSourceSettings audio{};

    // Skeletal AnimationPlayer settings (MeshInstance & CharacterBody3D)
    AnimationSettings animation{};
};

struct SunSettings {
    float azimuth_rad{0.55f};
    float elevation_deg{24.0f};
    float intensity{3.2f};
    glm::vec3 color{1.0f, 0.766f, 0.547f};
    float fog_density{0.0042f};
    bool cast_shadows{true};
    std::uint32_t shadow_resolution{2048u};
    float shadow_radius{120.0f};
    float shadow_bias{0.0015f};
    float csm_lambda{0.65f};
    float sky_turbidity{2.2f};
    float atmosphere_density{1.0f};
    float ibl_intensity{0.85f};
    bool debug_cascades{false};

    [[nodiscard]] glm::vec3 direction() const noexcept;
    [[nodiscard]] glm::vec3 hdr_radiance() const noexcept { return color * intensity; }
};

struct TerrainSettings {
    rhi::QualityPreset quality{rhi::QualityPreset::Medium};
    float world_size{360.0f};
    float max_height{48.0f};
    std::uint32_t seed{1337u};
    std::uint32_t octaves{4u};
};

struct SwarmSettings {
    std::uint32_t entity_count{10000u};
    bool frustum_culling{true};
    bool use_gpu_culling{true};
    float lod1_distance{45.0f};
    float lod2_distance{110.0f};
    float sim_speed{1.0f};
    std::uint32_t spawn_seed{2026u};
};

/// Fixed-size scene state snapshot for lossless Play -> Stop & Undo/Redo restoration (zero heap allocation).
struct SceneSnapshot {
    std::array<SceneNode, kMaxSceneNodes> entries{};
    std::size_t count{0};
    NodeId next_id{1};
    SunSettings sun{};
    TerrainSettings terrain{};
    SwarmSettings swarm{};
    float camera_fov{55.0f};
    float camera_move_speed{28.0f};
    bool camera_clamp_to_terrain{true};
};

/// Flat contiguous scene node store with parent-child links and zero per-frame heap allocations.
class Scene {
public:
    Scene() noexcept { reset_default(); }

    void clear_empty(rhi::QualityPreset initial_quality = rhi::QualityPreset::Medium) noexcept;
    void reset_default(rhi::QualityPreset initial_quality = rhi::QualityPreset::Medium) noexcept;
    void resolve_role_ids() noexcept;

    NodeId add_node(std::string_view name, NodeType type = NodeType::Empty, NodeId parent_id = kInvalidNodeId) noexcept;
    bool remove_node(NodeId id) noexcept;

    [[nodiscard]] SceneNode* find_node(NodeId id) noexcept;
    [[nodiscard]] const SceneNode* find_node(NodeId id) const noexcept;
    [[nodiscard]] SceneNode* find_node_by_name(std::string_view name) noexcept;
    [[nodiscard]] const SceneNode* find_node_by_name(std::string_view name) const noexcept;

    [[nodiscard]] std::span<SceneNode> nodes() noexcept { return {nodes_.data(), count_}; }
    [[nodiscard]] std::span<const SceneNode> nodes() const noexcept { return {nodes_.data(), count_}; }
    [[nodiscard]] std::size_t node_count() const noexcept { return count_; }

    [[nodiscard]] NodeId root_id() const noexcept { return root_id_; }
    [[nodiscard]] NodeId camera_node_id() const noexcept { return camera_node_id_; }
    [[nodiscard]] NodeId sun_node_id() const noexcept { return sun_node_id_; }
    [[nodiscard]] NodeId terrain_node_id() const noexcept { return terrain_node_id_; }
    [[nodiscard]] NodeId swarm_node_id() const noexcept { return swarm_node_id_; }
    [[nodiscard]] NodeId sample_pillar_node_id() const noexcept { return sample_pillar_node_id_; }
    [[nodiscard]] NodeId player_node_id() const noexcept { return player_node_id_; }
    [[nodiscard]] NodeId beacon_audio_node_id() const noexcept { return beacon_audio_node_id_; }

    [[nodiscard]] SunSettings& sun() noexcept { return sun_; }
    [[nodiscard]] const SunSettings& sun() const noexcept { return sun_; }
    [[nodiscard]] TerrainSettings& terrain() noexcept { return terrain_; }
    [[nodiscard]] const TerrainSettings& terrain() const noexcept { return terrain_; }
    [[nodiscard]] SwarmSettings& swarm() noexcept { return swarm_; }
    [[nodiscard]] const SwarmSettings& swarm() const noexcept { return swarm_; }

    [[nodiscard]] glm::mat4 world_matrix(NodeId id) const noexcept;

    void sync_from_camera(const Camera& cam) noexcept;
    void sync_to_camera(Camera& cam) const noexcept;
    void sync_to_sun_from_node() noexcept;
    void sync_from_sun_to_node() noexcept;

    void capture_snapshot_into(const Camera& cam, SceneSnapshot& out) const noexcept;
    [[nodiscard]] SceneSnapshot capture_snapshot(const Camera& cam) const noexcept;
    void restore_snapshot(const SceneSnapshot& snap, Camera& cam) noexcept;

    static void set_node_name(SceneNode& node, std::string_view name) noexcept;
    static void set_node_script(SceneNode& node, std::string_view path) noexcept;
    static void set_node_asset(SceneNode& node, std::string_view path) noexcept;
    static void set_node_audio(SceneNode& node, std::string_view path) noexcept;

private:
    std::array<SceneNode, kMaxSceneNodes> nodes_{};
    std::size_t count_{0};
    NodeId next_id_{1};

    NodeId root_id_{kInvalidNodeId};
    NodeId camera_node_id_{kInvalidNodeId};
    NodeId sun_node_id_{kInvalidNodeId};
    NodeId terrain_node_id_{kInvalidNodeId};
    NodeId swarm_node_id_{kInvalidNodeId};
    NodeId sample_pillar_node_id_{kInvalidNodeId};
    NodeId player_node_id_{kInvalidNodeId};
    NodeId beacon_audio_node_id_{kInvalidNodeId};

    SunSettings sun_{};
    TerrainSettings terrain_{};
    SwarmSettings swarm_{};
};

}  // namespace irige::scene
