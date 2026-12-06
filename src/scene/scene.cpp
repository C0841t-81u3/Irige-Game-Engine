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
        case NodeType::EntitySwarm:      return "EntitySwarm";
        case NodeType::MeshInstance:     return "MeshInstance";
        case NodeType::CharacterBody3D:  return "CharacterBody3D";
        case NodeType::AudioSource3D:    return "AudioSource3D";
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

Transform Transform::from_matrix(const glm::mat4& m) noexcept {
    Transform out{};
    out.position = glm::vec3(m[3]);

    glm::vec3 c0{m[0]};
    glm::vec3 c1{m[1]};
    glm::vec3 c2{m[2]};
    float sx = glm::length(c0);
    float sy = glm::length(c1);
    float sz = glm::length(c2);

    constexpr float kMinScale = 1e-5f;
    if (sx < kMinScale) {
        sx = kMinScale;
    }
    if (sy < kMinScale) {
        sy = kMinScale;
    }
    if (sz < kMinScale) {
        sz = kMinScale;
    }

    if (glm::dot(glm::cross(c0, c1), c2) < 0.0f) {
        sx = -sx;
        c0 = -c0;
    }

    out.scale = glm::vec3{sx, sy, sz};
    const glm::vec3 r0 = c0 / std::abs(sx);
    const glm::vec3 r1 = c1 / sy;
    const glm::vec3 r2 = c2 / sz;

    // Exact inverse of intrinsic YXZ Euler rotation matrix: Ry(y) * Rx(x) * Rz(z)
    const float rx = std::asin(std::clamp(-r2.y, -1.0f, 1.0f));
    const float cos_x = std::cos(rx);
    float ry = 0.0f;
    float rz = 0.0f;
    if (std::abs(cos_x) > 1e-4f) {
        ry = std::atan2(r2.x, r2.z);
        rz = std::atan2(r0.y, r1.y);
    } else {
        rz = 0.0f;
        ry = std::atan2(-r0.z, r0.x);
    }
    out.rotation_deg = glm::degrees(glm::vec3{rx, ry, rz});
    return out;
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

void Scene::set_node_asset(SceneNode& node, std::string_view path) noexcept {
    copy_cstr(node.asset_path, kMaxScriptPathLen, path);
}

void Scene::set_node_audio(SceneNode& node, std::string_view path) noexcept {
    copy_cstr(node.audio.audio_path, kMaxScriptPathLen, path);
}

void Scene::clear_empty(rhi::QualityPreset initial_quality) noexcept {
    count_ = 0;
    next_id_ = 1;
    nodes_ = {};
    root_id_ = kInvalidNodeId;
    camera_node_id_ = kInvalidNodeId;
    sun_node_id_ = kInvalidNodeId;
    terrain_node_id_ = kInvalidNodeId;
    swarm_node_id_ = kInvalidNodeId;
    sample_pillar_node_id_ = kInvalidNodeId;
    player_node_id_ = kInvalidNodeId;
    beacon_audio_node_id_ = kInvalidNodeId;
    sun_ = {};
    terrain_ = {};
    terrain_.quality = initial_quality;
    swarm_ = {};
}

void Scene::resolve_role_ids() noexcept {
    root_id_ = kInvalidNodeId;
    camera_node_id_ = kInvalidNodeId;
    sun_node_id_ = kInvalidNodeId;
    terrain_node_id_ = kInvalidNodeId;
    swarm_node_id_ = kInvalidNodeId;
    sample_pillar_node_id_ = kInvalidNodeId;
    player_node_id_ = kInvalidNodeId;
    beacon_audio_node_id_ = kInvalidNodeId;

    for (std::size_t i = 0; i < count_; ++i) {
        const SceneNode& n = nodes_[i];
        const std::string_view name(n.name);
        if (n.type == NodeType::Root && root_id_ == kInvalidNodeId) {
            root_id_ = n.id;
        } else if (n.type == NodeType::Camera &&
                   (camera_node_id_ == kInvalidNodeId || name == "MainCamera")) {
            camera_node_id_ = n.id;
        } else if (n.type == NodeType::DirectionalLight &&
                   (sun_node_id_ == kInvalidNodeId || name == "SunLight")) {
            sun_node_id_ = n.id;
        } else if (n.type == NodeType::Terrain &&
                   (terrain_node_id_ == kInvalidNodeId || name == "Terrain")) {
            terrain_node_id_ = n.id;
        } else if (n.type == NodeType::EntitySwarm &&
                   (swarm_node_id_ == kInvalidNodeId || name == "EntitySwarm")) {
            swarm_node_id_ = n.id;
        } else if (n.type == NodeType::MeshInstance &&
                   sample_pillar_node_id_ == kInvalidNodeId &&
                   name == "SamplePillar") {
            sample_pillar_node_id_ = n.id;
        } else if (n.type == NodeType::CharacterBody3D &&
                   (player_node_id_ == kInvalidNodeId || name == "Player")) {
            player_node_id_ = n.id;
        } else if (n.type == NodeType::AudioSource3D &&
                   (beacon_audio_node_id_ == kInvalidNodeId || name == "BeaconAudio")) {
            beacon_audio_node_id_ = n.id;
        }
    }
}

void Scene::reset_default(rhi::QualityPreset initial_quality) noexcept {
    clear_empty(initial_quality);

    root_id_ = add_node("Root", NodeType::Root, kInvalidNodeId);
    camera_node_id_ = add_node("MainCamera", NodeType::Camera, root_id_);
    if (SceneNode* cam = find_node(camera_node_id_)) {
        cam->transform.position = glm::vec3{0.0f, 38.0f, 90.0f};
        cam->transform.rotation_deg = glm::vec3{-18.0f, -90.0f, 0.0f};
    }

    sun_node_id_ = add_node("SunLight", NodeType::DirectionalLight, root_id_);
    if (SceneNode* sun_node = find_node(sun_node_id_)) {
        sun_node->transform.position = glm::vec3{0.0f, 60.0f, 0.0f};
        sync_from_sun_to_node();
    }

    terrain_node_id_ = add_node("Terrain", NodeType::Terrain, root_id_);
    swarm_node_id_ = add_node("EntitySwarm", NodeType::EntitySwarm, root_id_);
    sample_pillar_node_id_ = add_node("SamplePillar", NodeType::MeshInstance, root_id_);
    if (SceneNode* pillar = find_node(sample_pillar_node_id_)) {
        pillar->transform.position = glm::vec3{0.0f, 12.0f, 24.0f};
        pillar->transform.scale = glm::vec3{3.5f, 3.5f, 3.5f};
        set_node_asset(*pillar, "assets/models/sample_pillar.glb");
    }

    player_node_id_ = add_node("Player", NodeType::CharacterBody3D, root_id_);
    if (SceneNode* player = find_node(player_node_id_)) {
        player->transform.position = glm::vec3{0.0f, 12.0f, 30.0f};
        set_node_asset(*player, "assets/models/sample_character.glb");
        player->albedo_tint = glm::vec3{1.0f, 1.0f, 1.0f};
        player->animation = AnimationSettings{};
        player->character_state.position[0] = player->transform.position.x;
        player->character_state.position[1] = player->transform.position.y;
        player->character_state.position[2] = player->transform.position.z;
    }

    beacon_audio_node_id_ = add_node("BeaconAudio", NodeType::AudioSource3D, root_id_);
    if (SceneNode* beacon = find_node(beacon_audio_node_id_)) {
        beacon->transform.position = glm::vec3{0.0f, 14.5f, 24.0f};
        set_node_audio(*beacon, "assets/audio/beacon_chime.wav");
        beacon->audio.volume = 0.85f;
        beacon->audio.pitch = 1.0f;
        beacon->audio.min_distance = 3.0f;
        beacon->audio.max_distance = 40.0f;
        beacon->audio.spatialized = true;
        beacon->audio.looping = true;
        beacon->audio.autoplay = true;
    }
}

NodeId Scene::add_node(std::string_view name, NodeType type, NodeId parent_id) noexcept {
    if (count_ >= kMaxSceneNodes) {
        return kInvalidNodeId;
    }
    if (type == NodeType::Root && root_id_ != kInvalidNodeId) {
        return kInvalidNodeId;
    }

    NodeId resolved_parent = parent_id;
    if (type != NodeType::Root) {
        if (resolved_parent == kInvalidNodeId || find_node(resolved_parent) == nullptr) {
            resolved_parent = root_id_;
        }
    } else {
        resolved_parent = kInvalidNodeId;
    }

    SceneNode& node = nodes_[count_++];
    node = SceneNode{};
    node.id = next_id_++;
    node.parent_id = resolved_parent;
    node.type = type;
    node.active = true;
    node.script_enabled = true;
    if (type == NodeType::CharacterBody3D) {
        node.albedo_tint = glm::vec3{0.22f, 0.70f, 0.92f};
    }
    set_node_name(node, name.empty() ? "Node3D" : name);
    if (type == NodeType::Root) {
        root_id_ = node.id;
    }
    return node.id;
}

bool Scene::remove_node(NodeId id) noexcept {
    if (id == kInvalidNodeId || id == root_id_ || id == camera_node_id_ ||
        id == sun_node_id_ || id == terrain_node_id_ || id == swarm_node_id_) {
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
    resolve_role_ids();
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

glm::mat4 Scene::world_matrix(NodeId id) const noexcept {
    const SceneNode* node = find_node(id);
    if (!node) {
        return glm::mat4(1.0f);
    }

    std::array<const SceneNode*, kMaxSceneNodes> chain{};
    std::size_t depth = 0;
    const SceneNode* curr = node;
    while (curr && depth < kMaxSceneNodes) {
        chain[depth++] = curr;
        if (curr->parent_id == kInvalidNodeId || curr->parent_id == curr->id) {
            break;
        }
        curr = find_node(curr->parent_id);
    }

    glm::mat4 world(1.0f);
    for (std::size_t i = depth; i > 0; --i) {
        world = world * chain[i - 1]->transform.matrix();
    }
    return world;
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

void Scene::sync_to_sun_from_node() noexcept {
    if (const SceneNode* sun_node = find_node(sun_node_id_)) {
        constexpr float kTwoPi = 6.28318530717958647692f;
        if (std::isfinite(sun_node->transform.rotation_deg.y)) {
            float rad = std::fmod(glm::radians(sun_node->transform.rotation_deg.y), kTwoPi);
            if (rad < 0.0f) {
                rad += kTwoPi;
            }
            sun_.azimuth_rad = rad;
        }
        if (std::isfinite(sun_node->transform.rotation_deg.x)) {
            sun_.elevation_deg = std::clamp(-sun_node->transform.rotation_deg.x, -89.0f, 89.0f);
        }
    }
}

void Scene::sync_from_sun_to_node() noexcept {
    if (SceneNode* sun_node = find_node(sun_node_id_)) {
        sun_node->transform.rotation_deg.x = -sun_.elevation_deg;
        sun_node->transform.rotation_deg.y = glm::degrees(sun_.azimuth_rad);
    }
}

SceneSnapshot Scene::capture_snapshot(const Camera& cam) const noexcept {
    SceneSnapshot snap{};
    snap.count = count_;
    for (std::size_t i = 0; i < count_; ++i) {
        snap.entries[i].id = nodes_[i].id;
        snap.entries[i].transform = nodes_[i].transform;
        snap.entries[i].active = nodes_[i].active;
        snap.entries[i].albedo_tint = nodes_[i].albedo_tint;
        snap.entries[i].metallic_scale = nodes_[i].metallic_scale;
        snap.entries[i].roughness_scale = nodes_[i].roughness_scale;
        snap.entries[i].cast_shadows = nodes_[i].cast_shadows;
        snap.entries[i].character = nodes_[i].character;
        snap.entries[i].character_state = nodes_[i].character_state;
        snap.entries[i].audio = nodes_[i].audio;
        snap.entries[i].animation = nodes_[i].animation;
    }
    snap.sun = sun_;
    snap.swarm = swarm_;
    snap.camera_fov = cam.fov_deg;
    return snap;
}

void Scene::restore_snapshot(const SceneSnapshot& snap, Camera& cam) noexcept {
    for (std::size_t i = 0; i < snap.count; ++i) {
        if (SceneNode* node = find_node(snap.entries[i].id)) {
            node->transform = snap.entries[i].transform;
            node->active = snap.entries[i].active;
            node->albedo_tint = snap.entries[i].albedo_tint;
            node->metallic_scale = snap.entries[i].metallic_scale;
            node->roughness_scale = snap.entries[i].roughness_scale;
            node->cast_shadows = snap.entries[i].cast_shadows;
            node->character = snap.entries[i].character;
            node->character_state = snap.entries[i].character_state;
            node->audio = snap.entries[i].audio;
            node->animation = snap.entries[i].animation;
        }
    }
    sun_ = snap.sun;
    swarm_ = snap.swarm;
    cam.fov_deg = snap.camera_fov;
    sync_to_camera(cam);
    sync_from_sun_to_node();
}

}  // namespace irige::scene
