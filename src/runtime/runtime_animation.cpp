#include "runtime/engine_runtime.hpp"

#include <algorithm>
#include <cmath>

namespace irige::runtime {

EngineRuntime::AnimSlot* EngineRuntime::find_anim_slot(scene::NodeId node_id) noexcept {
    if (node_id == scene::kInvalidNodeId) {
        return nullptr;
    }
    for (auto& slot : anim_slots_) {
        if (slot.node_id == node_id) {
            return &slot;
        }
    }
    return nullptr;
}

const EngineRuntime::AnimSlot* EngineRuntime::find_anim_slot(scene::NodeId node_id) const noexcept {
    if (node_id == scene::kInvalidNodeId) {
        return nullptr;
    }
    for (const auto& slot : anim_slots_) {
        if (slot.node_id == node_id) {
            return &slot;
        }
    }
    return nullptr;
}

EngineRuntime::AnimSlot* EngineRuntime::acquire_anim_slot(scene::NodeId node_id) noexcept {
    if (node_id == scene::kInvalidNodeId) {
        return nullptr;
    }
    if (AnimSlot* existing = find_anim_slot(node_id)) {
        return existing;
    }
    for (auto& slot : anim_slots_) {
        if (slot.node_id == scene::kInvalidNodeId) {
            slot = AnimSlot{};
            slot.node_id = node_id;
            return &slot;
        }
    }
    return nullptr;
}

void EngineRuntime::clear_anim_slots() noexcept {
    for (auto& slot : anim_slots_) {
        slot = AnimSlot{};
    }
}

const animation::AnimationPlayer* EngineRuntime::find_animation_player(scene::NodeId node_id) const noexcept {
    const AnimSlot* slot = find_anim_slot(node_id);
    return (slot && slot->bound) ? &slot->player : nullptr;
}

std::span<const glm::mat4> EngineRuntime::node_skin_matrices(scene::NodeId node_id) const noexcept {
    const AnimSlot* slot = find_anim_slot(node_id);
    return (slot && slot->bound) ? slot->player.skin_matrices() : std::span<const glm::mat4>{};
}

void EngineRuntime::sync_node_animation(scene::SceneNode& node) noexcept {
    const assets::Skeleton* skel = lookup_node_skeleton(node);
    AnimSlot* slot = find_anim_slot(node.id);
    if (!skel || skel->empty()) {
        if (slot) {
            *slot = AnimSlot{};
        }
        return;
    }
    if (!slot) {
        slot = acquire_anim_slot(node.id);
        if (!slot) {
            return;
        }
    }
    const bool need_reset = !slot->bound || slot->last_model_cache_idx != node.model_cache_idx;
    if (need_reset) {
        slot->bound = true;
        slot->last_model_cache_idx = node.model_cache_idx;
        slot->last_auto_clip = -1;
        slot->player.reset_to_bind(skel);
        if (!skel->clips.empty()) {
            const int max_clip = static_cast<int>(skel->clips.size()) - 1;
            node.animation.clip_index = std::clamp(node.animation.clip_index, 0, max_clip);
            slot->player.play_clip(node.animation.clip_index, true);
        }
    }
    slot->player.set_looping(node.animation.looping);
    slot->player.set_playing(node.animation.playing);
    slot->player.set_playback_speed(node.animation.playback_speed);
    slot->player.evaluate_pose(skel);
}

void EngineRuntime::sync_all_animations(bool reset_pose) noexcept {
    for (auto& slot : anim_slots_) {
        if (slot.node_id == scene::kInvalidNodeId) {
            continue;
        }
        const scene::SceneNode* node = scene_.find_node(slot.node_id);
        const assets::Skeleton* skel = node ? lookup_node_skeleton(*node) : nullptr;
        if (!node || !skel || skel->empty()) {
            slot = AnimSlot{};
        } else if (reset_pose) {
            slot.bound = false;
        }
    }

    for (scene::SceneNode& node : scene_.nodes()) {
        if (node.type == scene::NodeType::MeshInstance ||
            node.type == scene::NodeType::CharacterBody3D) {
            sync_node_animation(node);
        }
    }
}

bool EngineRuntime::play_node_animation(scene::NodeId node_id, int clip_index, float crossfade_sec) noexcept {
    scene::SceneNode* node = scene_.find_node(node_id);
    if (!node || !node->active) {
        return false;
    }
    const assets::Skeleton* skel = lookup_node_skeleton(*node);
    if (!skel || skel->empty() || clip_index < 0 ||
        clip_index >= static_cast<int>(skel->clips.size())) {
        return false;
    }
    AnimSlot* slot = acquire_anim_slot(node_id);
    if (!slot) {
        return false;
    }
    if (!slot->bound || slot->last_model_cache_idx != node->model_cache_idx) {
        slot->bound = true;
        slot->last_model_cache_idx = node->model_cache_idx;
        slot->player.reset_to_bind(skel);
    }

    const float safe_blend = std::isfinite(crossfade_sec)
        ? std::clamp(crossfade_sec, 0.0f, 5.0f)
        : 0.0f;
    node->animation.clip_index = clip_index;
    node->animation.playing = true;
    if (node->type == scene::NodeType::CharacterBody3D && skel->clips.size() >= 2u) {
        const float vx = node->character_state.velocity[0];
        const float vz = node->character_state.velocity[2];
        const float horiz_speed = std::sqrt(vx * vx + vz * vz);
        slot->last_auto_clip = (horiz_speed > 0.35f) ? 1 : 0;
    }

    if (safe_blend > 1e-4f) {
        slot->player.crossfade_to(clip_index, safe_blend);
    } else {
        slot->player.play_clip(clip_index, true);
    }
    slot->player.set_looping(node->animation.looping);
    slot->player.set_playing(true);
    slot->player.set_playback_speed(node->animation.playback_speed);
    slot->player.evaluate_pose(skel);
    return true;
}

bool EngineRuntime::set_node_animation_time(scene::NodeId node_id, float time_sec) noexcept {
    scene::SceneNode* node = scene_.find_node(node_id);
    if (!node) {
        return false;
    }
    const assets::Skeleton* skel = lookup_node_skeleton(*node);
    if (!skel || skel->empty()) {
        return false;
    }
    AnimSlot* slot = acquire_anim_slot(node_id);
    if (!slot) {
        return false;
    }
    if (!slot->bound || slot->last_model_cache_idx != node->model_cache_idx) {
        slot->bound = true;
        slot->last_model_cache_idx = node->model_cache_idx;
        slot->player.reset_to_bind(skel);
        if (!skel->clips.empty()) {
            const int max_clip = static_cast<int>(skel->clips.size()) - 1;
            node->animation.clip_index = std::clamp(node->animation.clip_index, 0, max_clip);
            slot->player.play_clip(node->animation.clip_index, true);
        }
    }
    slot->player.set_looping(node->animation.looping);
    slot->player.set_playback_speed(node->animation.playback_speed);
    slot->player.set_time(skel, time_sec);
    return true;
}

void EngineRuntime::step_animations(float dt, core::FrameProfiler* profiler) noexcept {
    core::ScopedProfilePass anim_scope(profiler, core::ProfilePass::Animation);
    const bool in_play = (sim_state_ == SimulationState::Playing);
    for (scene::SceneNode& node : scene_.nodes()) {
        if (!node.active ||
            (node.type != scene::NodeType::MeshInstance &&
             node.type != scene::NodeType::CharacterBody3D)) {
            continue;
        }
        const assets::Skeleton* skel = lookup_node_skeleton(node);
        if (!skel || skel->empty()) {
            continue;
        }
        AnimSlot* slot = acquire_anim_slot(node.id);
        if (!slot) {
            continue;
        }
        if (!slot->bound || slot->last_model_cache_idx != node.model_cache_idx) {
            slot->bound = true;
            slot->last_model_cache_idx = node.model_cache_idx;
            slot->last_auto_clip = (in_play && node.type == scene::NodeType::CharacterBody3D &&
                                    skel->clips.size() >= 2u)
                ? 0
                : -1;
            slot->player.reset_to_bind(skel);
            if (!skel->clips.empty()) {
                const int max_clip = static_cast<int>(skel->clips.size()) - 1;
                node.animation.clip_index = std::clamp(node.animation.clip_index, 0, max_clip);
                slot->player.play_clip(node.animation.clip_index, true);
            }
        }

        if (in_play && node.type == scene::NodeType::CharacterBody3D && skel->clips.size() >= 2u) {
            const float vx = node.character_state.velocity[0];
            const float vz = node.character_state.velocity[2];
            const float horiz_speed = std::sqrt(vx * vx + vz * vz);
            const int desired_clip = (horiz_speed > 0.35f) ? 1 : 0;
            if (slot->last_auto_clip < 0) {
                slot->last_auto_clip = desired_clip;
            } else if (desired_clip != slot->last_auto_clip) {
                const float blend_sec = std::clamp(node.animation.crossfade_duration, 0.0f, 1.0f);
                if (blend_sec > 1e-4f) {
                    slot->player.crossfade_to(desired_clip, blend_sec);
                } else {
                    slot->player.play_clip(desired_clip, true);
                }
                node.animation.clip_index = desired_clip;
                node.animation.playing = true;
                slot->last_auto_clip = desired_clip;
            }
        }

        slot->player.set_looping(node.animation.looping);
        slot->player.set_playing(node.animation.playing);
        slot->player.set_playback_speed(node.animation.playback_speed);
        slot->player.step(skel, dt);
        node.animation.playing = slot->player.is_playing();
    }
}

}  // namespace irige::runtime
