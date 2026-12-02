#include "scene/scene.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>

namespace irige::scene {

namespace {

void copy_cstr(char* dst, std::size_t dst_cap, std::string_view src) noexcept {
    if (dst_cap == 0) {
        return;
    }
    const std::size_t n = std::min(src.size(), dst_cap - 1);
    if (n > 0) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

}  // namespace

const char* node_type_label(NodeType type) noexcept {
    switch (type) {
        case NodeType::Empty:            return "Node3D";
        case NodeType::Root:             return "Root";
        case NodeType::Camera:           return "Camera3D";
        case NodeType::DirectionalLight: return "SunLight";
        case NodeType::Terrain:          return "Terrain";
    }
    return "Node3D";
}

glm::mat4 Transform::matrix() const noexcept {
    glm::mat4 m(1.0f);
    m = glm::translate(m, position);
    m = glm::rotate(m, glm::radians(rotation_deg.y), glm::vec3{0.0f, 1.0f, 0.0f});
    m = glm::rotate(m, glm::radians(rotation_deg.x), glm::vec3{1.0f, 0.0f, 0.0f});
    m = glm::rotate(m, glm::radians(rotation_deg.z), glm::vec3{0.0f, 0.0f, 1.0f});
    m = glm::scale(m, scale);
    return m;
}

glm::vec3 SunSettings::direction() const noexcept {
    const float elev_rad = glm::radians(std::clamp(elevation_deg, -89.0f, 89.0f));
    const float cos_elev = std::cos(elev_rad);
    return glm::normalize(glm::vec3{
        cos_elev * std::cos(azimuth_rad),
        std::sin(elev_rad),
        cos_elev * std::sin(azimuth_rad),
    });
}

void Scene::set_node_name(SceneNode& node, std::string_view name) noexcept {
    copy_cstr(node.name, kMaxNodeNameLen, name);
}

void Scene::set_node_script(SceneNode& node, std::string_view path) noexcept {
    copy_cstr(node.script_path, kMaxScriptPathLen, path);
}

void Scene::reset_default(rhi::QualityPreset initial_quality) noexcept {
    count_ = 0;
    next_id_ = 1;
    nodes_ = {};
    sun_ = {};
    terrain_ = {};
    terrain_.quality = initial_quality;

    root_id_ = add_node("Root", NodeType::Root, kInvalidNodeId);
    camera_node_id_ = add_node("MainCamera", NodeType::Camera, root_id_);
    if (SceneNode* cam = find_node(camera_node_id_)) {
        cam->transform.position = glm::vec3{0.0f, 38.0f, 90.0f};
        cam->transform.rotation_deg = glm::vec3{-18.0f, -90.0f, 0.0f};
    }

    sun_node_id_ = add_node("SunLight", NodeType::DirectionalLight, root_id_);
    if (SceneNode* sun_node = find_node(sun_node_id_)) {
        sun_node->transform.position = glm::vec3{0.0f, 60.0f, 0.0f};
        sun_node->transform.rotation_deg = glm::vec3{-sun_.elevation_deg, glm::degrees(sun_.azimuth_rad), 0.0f};
    }

    terrain_node_id_ = add_node("Terrain", NodeType::Terrain, root_id_);
}

NodeId Scene::add_node(std::string_view name, NodeType type, NodeId parent_id) noexcept {
    if (count_ >= kMaxSceneNodes) {
        return kInvalidNodeId;
    }

    NodeId resolved_parent = parent_id;
    if (type != NodeType::Root && resolved_parent == kInvalidNodeId) {
        resolved_parent = root_id_;
    }

    SceneNode& node = nodes_[count_++];
    node = SceneNode{};
    node.id = next_id_++;
    node.parent_id = resolved_parent;
    node.type = type;
    node.active = true;
    node.script_enabled = true;
    set_node_name(node, name.empty() ? "Node3D" : name);
    return node.id;
}

bool Scene::remove_node(NodeId id) noexcept {
    if (id == kInvalidNodeId || id == root_id_ || id == camera_node_id_ || id == sun_node_id_ || id == terrain_node_id_) {
        return false;
    }

    // Mark subtree for removal without heap allocation
    std::array<bool, kMaxSceneNodes> remove_mask{};
    bool found = false;
    for (std::size_t i = 0; i < count_; ++i) {
        if (nodes_[i].id == id) {
            remove_mask[i] = true;
            found = true;
            break;
        }
    }
    if (!found) {
        return false;
    }

    bool changed = true;
    while (changed) {
        changed = false;
        for (std::size_t i = 0; i < count_; ++i) {
            if (remove_mask[i]) {
                continue;
            }
            for (std::size_t j = 0; j < count_; ++j) {
                if (remove_mask[j] && nodes_[i].parent_id == nodes_[j].id) {
                    remove_mask[i] = true;
                    changed = true;
                    break;
                }
            }
        }
    }

    std::size_t write_idx = 0;
    for (std::size_t i = 0; i < count_; ++i) {
        if (!remove_mask[i]) {
            if (write_idx != i) {
                nodes_[write_idx] = nodes_[i];
            }
            ++write_idx;
        }
    }
    for (std::size_t i = write_idx; i < count_; ++i) {
        nodes_[i] = SceneNode{};
    }
    count_ = write_idx;
    return true;
}

SceneNode* Scene::find_node(NodeId id) noexcept {
    for (std::size_t i = 0; i < count_; ++i) {
        if (nodes_[i].id == id) {
            return &nodes_[i];
        }
    }
    return nullptr;
}

const SceneNode* Scene::find_node(NodeId id) const noexcept {
    for (std::size_t i = 0; i < count_; ++i) {
        if (nodes_[i].id == id) {
            return &nodes_[i];
        }
    }
    return nullptr;
}

SceneNode* Scene::find_node_by_name(std::string_view name) noexcept {
    for (std::size_t i = 0; i < count_; ++i) {
        if (std::string_view(nodes_[i].name) == name) {
            return &nodes_[i];
        }
    }
    return nullptr;
}

const SceneNode* Scene::find_node_by_name(std::string_view name) const noexcept {
    for (std::size_t i = 0; i < count_; ++i) {
        if (std::string_view(nodes_[i].name) == name) {
            return &nodes_[i];
        }
    }
    return nullptr;
}

void Scene::sync_from_camera(const Camera& cam) noexcept {
    if (SceneNode* node = find_node(camera_node_id_)) {
        node->transform.position = cam.position;
        node->transform.rotation_deg.x = cam.pitch_deg;
        node->transform.rotation_deg.y = cam.yaw_deg;
    }
}

void Scene::sync_to_camera(Camera& cam) const noexcept {
    if (const SceneNode* node = find_node(camera_node_id_)) {
        cam.position = node->transform.position;
        cam.pitch_deg = std::clamp(node->transform.rotation_deg.x, -85.0f, 85.0f);
        cam.yaw_deg = node->transform.rotation_deg.y;
    }
}

SceneSnapshot Scene::capture_snapshot(const Camera& cam) const noexcept {
    SceneSnapshot snap{};
    snap.count = count_;
    for (std::size_t i = 0; i < count_; ++i) {
        snap.transforms[i] = nodes_[i].transform;
    }
    snap.sun = sun_;
    snap.camera_fov = cam.fov_deg;
    return snap;
}

void Scene::restore_snapshot(const SceneSnapshot& snap, Camera& cam) noexcept {
    const std::size_t limit = std::min(count_, snap.count);
    for (std::size_t i = 0; i < limit; ++i) {
        nodes_[i].transform = snap.transforms[i];
    }
    sun_ = snap.sun;
    cam.fov_deg = snap.camera_fov;
    sync_to_camera(cam);
}

}  // namespace irige::scene
