#pragma once

#include <glm/glm.hpp>

#include "scene/scene.hpp"

namespace irige::scene {

struct Ray {
    glm::vec3 origin{0.0f};
    glm::vec3 direction{0.0f, 0.0f, -1.0f};
};

struct LocalBounds {
    glm::vec3 min{0.0f};
    glm::vec3 max{0.0f};
    bool valid{false};
};

struct PickResult {
    NodeId node_id{kInvalidNodeId};
    float distance{0.0f};
    glm::vec3 hit_point{0.0f};
    bool hit{false};
};

using BoundsLookupFn = LocalBounds (*)(const SceneNode& node, void* user_data) noexcept;

/// Unprojects a screen-space pixel inside `[rect_min_px, rect_min_px + rect_size_px]`
/// into a normalized world-space picking ray using `view` and `proj`.
[[nodiscard]] Ray screen_point_to_ray(
    glm::vec2 point_px,
    glm::vec2 rect_min_px,
    glm::vec2 rect_size_px,
    const glm::mat4& view,
    const glm::mat4& proj) noexcept;

/// Slab intersection against an axis-aligned bounding box.
[[nodiscard]] bool intersect_ray_aabb(
    const Ray& ray,
    const glm::vec3& box_min,
    const glm::vec3& box_max,
    float& out_t) noexcept;

/// Exact Ray vs. OBB intersection by transforming `world_ray` into the object's local space.
[[nodiscard]] bool intersect_ray_obb(
    const Ray& world_ray,
    const glm::mat4& world_matrix,
    const glm::vec3& local_min,
    const glm::vec3& local_max,
    float& out_world_t) noexcept;

/// Returns glTF local bounds for `MeshInstance` (via optional callback) or compact proxy bounds for editor nodes.
[[nodiscard]] LocalBounds resolve_node_local_bounds(
    const SceneNode& node,
    BoundsLookupFn mesh_lookup = nullptr,
    void* user_data = nullptr) noexcept;

/// Computes the nearest intersected active node along `world_ray` (zero heap allocations).
[[nodiscard]] PickResult pick_scene_node(
    const Scene& scene,
    const Ray& world_ray,
    BoundsLookupFn mesh_lookup = nullptr,
    void* user_data = nullptr,
    NodeId ignore_node_id = kInvalidNodeId) noexcept;

/// Computes a world-space framing center and bounding radius for camera focus (`F` hotkey).
void compute_node_focus_bounds(
    const Scene& scene,
    NodeId id,
    BoundsLookupFn mesh_lookup,
    void* user_data,
    glm::vec3& out_center,
    float& out_radius) noexcept;

}  // namespace irige::scene
