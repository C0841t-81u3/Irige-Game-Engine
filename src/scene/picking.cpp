#include "scene/picking.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace irige::scene {

Ray screen_point_to_ray(
    glm::vec2 point_px,
    glm::vec2 rect_min_px,
    glm::vec2 rect_size_px,
    const glm::mat4& view,
    const glm::mat4& proj) noexcept {
    const float safe_w = std::max(rect_size_px.x, 1.0f);
    const float safe_h = std::max(rect_size_px.y, 1.0f);

    const float u = (point_px.x - rect_min_px.x) / safe_w;
    const float v = (point_px.y - rect_min_px.y) / safe_h;
    const float ndc_x = u * 2.0f - 1.0f;
    const float ndc_y = 1.0f - v * 2.0f;

    const glm::mat4 vp = proj * view;
    const float det = glm::determinant(vp);
    if (std::abs(det) < 1e-8f) {
        return Ray{};
    }

    const glm::mat4 inv_vp = glm::inverse(vp);
    glm::vec4 near_clip = inv_vp * glm::vec4{ndc_x, ndc_y, -1.0f, 1.0f};
    glm::vec4 far_clip = inv_vp * glm::vec4{ndc_x, ndc_y, 1.0f, 1.0f};
    if (std::abs(near_clip.w) < 1e-6f || std::abs(far_clip.w) < 1e-6f) {
        return Ray{};
    }

    const glm::vec3 near_world = glm::vec3(near_clip) / near_clip.w;
    const glm::vec3 far_world = glm::vec3(far_clip) / far_clip.w;
    const glm::vec3 delta = far_world - near_world;
    const float len = glm::length(delta);

    Ray out{};
    out.origin = near_world;
    out.direction = (len > 1e-6f) ? (delta / len) : glm::vec3{0.0f, 0.0f, -1.0f};
    return out;
}

bool intersect_ray_aabb(
    const Ray& ray,
    const glm::vec3& box_min,
    const glm::vec3& box_max,
    float& out_t) noexcept {
    float t_min = -std::numeric_limits<float>::max();
    float t_max = std::numeric_limits<float>::max();

    for (int axis = 0; axis < 3; ++axis) {
        const float orig = ray.origin[axis];
        const float dir = ray.direction[axis];
        if (std::abs(dir) < 1e-7f) {
            if (orig < box_min[axis] || orig > box_max[axis]) {
                return false;
            }
            continue;
        }
        const float inv_d = 1.0f / dir;
        float t0 = (box_min[axis] - orig) * inv_d;
        float t1 = (box_max[axis] - orig) * inv_d;
        if (t0 > t1) {
            std::swap(t0, t1);
        }
        t_min = std::max(t_min, t0);
        t_max = std::min(t_max, t1);
        if (t_max < t_min) {
            return false;
        }
    }

    if (t_max < 0.0f) {
        return false;
    }
    // Reject hits where the ray originates inside the box (e.g. camera inside proxy bounds)
    if (t_min < 0.0f) {
        return false;
    }
    out_t = t_min;
    return true;
}

bool intersect_ray_obb(
    const Ray& world_ray,
    const glm::mat4& world_matrix,
    const glm::vec3& local_min,
    const glm::vec3& local_max,
    float& out_world_t) noexcept {
    const float det = glm::determinant(world_matrix);
    if (std::abs(det) < 1e-8f) {
        return false;
    }

    const glm::mat4 inv_world = glm::inverse(world_matrix);
    const glm::vec3 local_orig = glm::vec3(inv_world * glm::vec4{world_ray.origin, 1.0f});
    const glm::vec3 local_dir_raw = glm::vec3(inv_world * glm::vec4{world_ray.direction, 0.0f});
    const float local_dir_len = glm::length(local_dir_raw);
    if (local_dir_len < 1e-7f) {
        return false;
    }

    const Ray local_ray{local_orig, local_dir_raw / local_dir_len};
    float local_t = 0.0f;
    if (!intersect_ray_aabb(local_ray, local_min, local_max, local_t)) {
        return false;
    }

    const glm::vec3 local_hit = local_ray.origin + local_ray.direction * local_t;
    const glm::vec3 world_hit = glm::vec3(world_matrix * glm::vec4{local_hit, 1.0f});
    const float world_t = glm::dot(world_hit - world_ray.origin, world_ray.direction);
    if (world_t < 0.0f) {
        return false;
    }

    out_world_t = world_t;
    return true;
}

LocalBounds resolve_node_local_bounds(
    const SceneNode& node,
    BoundsLookupFn mesh_lookup,
    void* user_data) noexcept {
    switch (node.type) {
        case NodeType::Root:
        case NodeType::Terrain:
            return LocalBounds{};
        case NodeType::MeshInstance: {
            if (mesh_lookup) {
                const LocalBounds mesh_bounds = mesh_lookup(node, user_data);
                if (mesh_bounds.valid) {
                    return mesh_bounds;
                }
            }
            return LocalBounds{glm::vec3{-0.8f}, glm::vec3{0.8f}, true};
        }
        case NodeType::DirectionalLight:
            return LocalBounds{glm::vec3{-1.5f}, glm::vec3{1.5f}, true};
        case NodeType::Camera:
            return LocalBounds{glm::vec3{-1.0f}, glm::vec3{1.0f}, true};
        case NodeType::EntitySwarm:
            return LocalBounds{glm::vec3{-2.0f}, glm::vec3{2.0f}, true};
        case NodeType::CharacterBody3D: {
            const float r = std::max(0.15f, node.character.capsule_radius);
            const float h = std::max(0.4f, node.character.capsule_height);
            return LocalBounds{glm::vec3{-r, 0.0f, -r}, glm::vec3{r, h, r}, true};
        }
        case NodeType::AudioSource3D:
            return LocalBounds{glm::vec3{-0.75f}, glm::vec3{0.75f}, true};
        case NodeType::Empty:
            return LocalBounds{glm::vec3{-0.8f}, glm::vec3{0.8f}, true};
    }
    return LocalBounds{};
}

PickResult pick_scene_node(
    const Scene& scene,
    const Ray& world_ray,
    BoundsLookupFn mesh_lookup,
    void* user_data,
    NodeId ignore_node_id) noexcept {
    PickResult best{};
    float best_t = std::numeric_limits<float>::max();

    for (const SceneNode& node : scene.nodes()) {
        if (!node.active || node.id == ignore_node_id) {
            continue;
        }
        const LocalBounds bounds = resolve_node_local_bounds(node, mesh_lookup, user_data);
        if (!bounds.valid) {
            continue;
        }
        float hit_t = 0.0f;
        if (intersect_ray_obb(world_ray, scene.world_matrix(node.id), bounds.min, bounds.max, hit_t)) {
            if (hit_t < best_t) {
                best_t = hit_t;
                best.node_id = node.id;
                best.distance = hit_t;
                best.hit_point = world_ray.origin + world_ray.direction * hit_t;
                best.hit = true;
            }
        }
    }

    return best;
}

void compute_node_focus_bounds(
    const Scene& scene,
    NodeId id,
    BoundsLookupFn mesh_lookup,
    void* user_data,
    glm::vec3& out_center,
    float& out_radius) noexcept {
    const SceneNode* node = scene.find_node(id);
    if (!node) {
        out_center = glm::vec3{0.0f};
        out_radius = 12.0f;
        return;
    }

    const glm::mat4 world = scene.world_matrix(id);
    if (node->type == NodeType::Terrain || node->type == NodeType::EntitySwarm) {
        const float half_w = std::max(24.0f, scene.terrain().world_size * 0.25f);
        out_center = glm::vec3(world[3]) + glm::vec3{0.0f, scene.terrain().max_height * 0.25f, 0.0f};
        out_radius = half_w;
        return;
    }

    const LocalBounds local = resolve_node_local_bounds(*node, mesh_lookup, user_data);
    if (!local.valid) {
        out_center = glm::vec3(world[3]);
        out_radius = 10.0f;
        return;
    }

    glm::vec3 wmin(std::numeric_limits<float>::max());
    glm::vec3 wmax(-std::numeric_limits<float>::max());
    for (int ix = 0; ix < 2; ++ix) {
        for (int iy = 0; iy < 2; ++iy) {
            for (int iz = 0; iz < 2; ++iz) {
                const glm::vec3 corner{
                    ix ? local.max.x : local.min.x,
                    iy ? local.max.y : local.min.y,
                    iz ? local.max.z : local.min.z,
                };
                const glm::vec3 wc = glm::vec3(world * glm::vec4{corner, 1.0f});
                wmin = glm::min(wmin, wc);
                wmax = glm::max(wmax, wc);
            }
        }
    }
    out_center = (wmin + wmax) * 0.5f;
    out_radius = std::max(glm::length(wmax - wmin) * 0.5f, 2.5f);
}

}  // namespace irige::scene
