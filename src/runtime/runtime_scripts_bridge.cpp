#include "runtime/engine_runtime.hpp"

#include <algorithm>
#include <cmath>

namespace irige::runtime {

namespace {

constexpr float kTwoPi = 6.28318530717958647692f;

}  // namespace

void EngineRuntime::api_log(void* ctx, IrigeLogLevel level, const char* message) {
    if (const auto* self = static_cast<const EngineRuntime*>(ctx)) {
        self->log_message(level, message);
    }
}

IrigeNodeId EngineRuntime::api_find_node(void* ctx, const char* name) {
    const auto* self = static_cast<const EngineRuntime*>(ctx);
    if (!self || !name) {
        return scene::kInvalidNodeId;
    }
    if (const scene::SceneNode* node = self->scene_.find_node_by_name(name)) {
        return node->id;
    }
    return scene::kInvalidNodeId;
}

int EngineRuntime::api_get_node_transform(void* ctx, IrigeNodeId node_id, IrigeTransform* out_transform) {
    auto* self = static_cast<EngineRuntime*>(ctx);
    if (!self || !out_transform) {
        return 0;
    }
    if (node_id == self->scene_.camera_node_id()) {
        self->scene_.sync_from_camera(self->camera_);
    }
    const scene::SceneNode* node = self->scene_.find_node(node_id);
    if (!node) {
        return 0;
    }
    out_transform->position = {node->transform.position.x, node->transform.position.y, node->transform.position.z};
    out_transform->rotation_deg = {
        node->transform.rotation_deg.x,
        node->transform.rotation_deg.y,
        node->transform.rotation_deg.z,
    };
    out_transform->scale = {node->transform.scale.x, node->transform.scale.y, node->transform.scale.z};
    return 1;
}

int EngineRuntime::api_set_node_transform(void* ctx, IrigeNodeId node_id, const IrigeTransform* transform) {
    auto* self = static_cast<EngineRuntime*>(ctx);
    if (!self || !transform) {
        return 0;
    }
    scene::SceneNode* node = self->scene_.find_node(node_id);
    if (!node) {
        return 0;
    }
    node->transform.position = glm::vec3{transform->position.x, transform->position.y, transform->position.z};
    node->transform.rotation_deg = glm::vec3{transform->rotation_deg.x, transform->rotation_deg.y, transform->rotation_deg.z};
    node->transform.scale = glm::vec3{transform->scale.x, transform->scale.y, transform->scale.z};

    if (node_id == self->scene_.camera_node_id() && !self->follow_camera_active_) {
        self->scene_.sync_to_camera(self->camera_);
    } else if (node_id == self->scene_.sun_node_id()) {
        self->scene_.sync_to_sun_from_node();
    }
    if (node->type == scene::NodeType::MeshInstance) {
        self->colliders_dirty_ = true;
    } else if (node->type == scene::NodeType::CharacterBody3D) {
        node->character_state.position[0] = node->transform.position.x;
        node->character_state.position[1] = node->transform.position.y;
        node->character_state.position[2] = node->transform.position.z;
    }
    return 1;
}

float EngineRuntime::api_get_sun_angle(void* ctx) {
    const auto* self = static_cast<const EngineRuntime*>(ctx);
    return self ? self->scene_.sun().azimuth_rad : 0.0f;
}

void EngineRuntime::api_set_sun_angle(void* ctx, float angle_radians) {
    auto* self = static_cast<EngineRuntime*>(ctx);
    if (!self || !std::isfinite(angle_radians)) {
        return;
    }
    float wrapped = std::fmod(angle_radians, kTwoPi);
    if (wrapped < 0.0f) {
        wrapped += kTwoPi;
    }
    self->scene_.sun().azimuth_rad = wrapped;
    self->scene_.sync_from_sun_to_node();
}

std::uint32_t EngineRuntime::api_get_entity_count(void* ctx) {
    const auto* self = static_cast<const EngineRuntime*>(ctx);
    return (self && self->ecs_world_) ? irige_ecs_count(self->ecs_world_) : 0u;
}

std::uint32_t EngineRuntime::api_spawn_swarm(void* ctx, std::uint32_t count) {
    auto* self = static_cast<EngineRuntime*>(ctx);
    if (!self || !self->ecs_world_) {
        return 0u;
    }
    self->scene_.swarm().entity_count = std::min(count, static_cast<std::uint32_t>(IRIGE_ECS_MAX_ENTITIES));
    self->respawn_swarm();
    return irige_ecs_count(self->ecs_world_);
}

int EngineRuntime::api_get_character_grounded(void* ctx, IrigeNodeId node_id) {
    const auto* self = static_cast<const EngineRuntime*>(ctx);
    if (!self) {
        return 0;
    }
    const scene::SceneNode* node = self->scene_.find_node(node_id);
    if (!node || node->type != scene::NodeType::CharacterBody3D) {
        node = self->scene_.find_node(self->scene_.player_node_id());
    }
    if (!node || node->type != scene::NodeType::CharacterBody3D) {
        return 0;
    }
    return node->character_state.is_grounded != 0 ? 1 : 0;
}

int EngineRuntime::api_apply_character_impulse(void* ctx, IrigeNodeId node_id, const IrigeVec3* impulse) {
    auto* self = static_cast<EngineRuntime*>(ctx);
    if (!self || !impulse) {
        return 0;
    }
    if (!std::isfinite(impulse->x) || !std::isfinite(impulse->y) || !std::isfinite(impulse->z)) {
        return 0;
    }
    scene::SceneNode* node = self->scene_.find_node(node_id);
    if (!node || node->type != scene::NodeType::CharacterBody3D) {
        node = self->scene_.find_node(self->scene_.player_node_id());
    }
    if (!node || node->type != scene::NodeType::CharacterBody3D) {
        return 0;
    }
    node->character_state.velocity[0] += impulse->x;
    node->character_state.velocity[1] += impulse->y;
    node->character_state.velocity[2] += impulse->z;
    if (impulse->y > 0.1f) {
        node->character_state.is_grounded = 0u;
    }
    return 1;
}

int EngineRuntime::api_play_audio_node(void* ctx, std::int32_t node_id) {
    auto* self = static_cast<EngineRuntime*>(ctx);
    if (!self || node_id <= 0) {
        return 0;
    }
    const auto id = static_cast<scene::NodeId>(node_id);
    const scene::SceneNode* node = self->scene_.find_node(id);
    if (!node || !node->active || node->type != scene::NodeType::AudioSource3D) {
        return 0;
    }
    if (!self->audio_engine_.is_node_loaded(id) && !self->audio_engine_.is_node_failed(id)) {
        self->sync_audio_source(*node);
    }
    return self->audio_engine_.play_node(id) ? 1 : 0;
}

int EngineRuntime::api_stop_audio_node(void* ctx, std::int32_t node_id) {
    auto* self = static_cast<EngineRuntime*>(ctx);
    if (!self || node_id <= 0) {
        return 0;
    }
    const auto id = static_cast<scene::NodeId>(node_id);
    const scene::SceneNode* node = self->scene_.find_node(id);
    if (!node || node->type != scene::NodeType::AudioSource3D) {
        return 0;
    }
    return self->audio_engine_.stop_node(id) ? 1 : 0;
}

int EngineRuntime::api_set_audio_volume(void* ctx, std::int32_t node_id, float volume) {
    auto* self = static_cast<EngineRuntime*>(ctx);
    if (!self || node_id <= 0 || !std::isfinite(volume)) {
        return 0;
    }
    const auto id = static_cast<scene::NodeId>(node_id);
    scene::SceneNode* node = self->scene_.find_node(id);
    if (!node || node->type != scene::NodeType::AudioSource3D) {
        return 0;
    }
    const float clamped = std::clamp(volume, 0.0f, 4.0f);
    node->audio.volume = clamped;
    return self->audio_engine_.set_node_volume(id, node->active ? clamped : 0.0f) ? 1 : 0;
}

int EngineRuntime::api_play_animation(
    void* ctx,
    std::int32_t node_id,
    std::int32_t clip_index,
    float crossfade_sec) {
    auto* self = static_cast<EngineRuntime*>(ctx);
    if (!self || node_id <= 0 || clip_index < 0 || !std::isfinite(crossfade_sec)) {
        return 0;
    }
    return self->play_node_animation(static_cast<scene::NodeId>(node_id), clip_index, crossfade_sec) ? 1 : 0;
}

}  // namespace irige::runtime
