#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include <miniaudio.h>

#include "audio/audio_engine.hpp"

namespace irige::audio {

namespace detail {

inline void copy_cstr(char* dst, std::size_t cap, std::string_view src) noexcept {
    if (cap == 0u) {
        return;
    }
    const std::size_t n = std::min(src.size(), cap - 1u);
    if (n > 0u) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

inline glm::vec3 safe_normalize(const glm::vec3& v, const glm::vec3& fallback) noexcept {
    const float len_sq = glm::dot(v, v);
    if (!std::isfinite(len_sq) || len_sq <= 1e-8f) {
        return fallback;
    }
    return v * (1.0f / std::sqrt(len_sq));
}

struct SoundSlot {
    scene::NodeId node_id{scene::kInvalidNodeId};
    char raw_path[scene::kMaxScriptPathLen]{};
    char resolved_path[scene::kMaxScriptPathLen]{};
    bool has_sound{false};
    bool failed_load{false};
    bool is_paused{false};
    ma_sound sound{};
};

inline void release_slot(SoundSlot& slot) noexcept {
    if (slot.has_sound) {
        ma_sound_stop(&slot.sound);
        ma_sound_uninit(&slot.sound);
        slot.has_sound = false;
    }
    slot.node_id = scene::kInvalidNodeId;
    slot.raw_path[0] = '\0';
    slot.resolved_path[0] = '\0';
    slot.failed_load = false;
    slot.is_paused = false;
}

inline void apply_node_params(
    SoundSlot& slot,
    const scene::SceneNode& node,
    const glm::vec3& world_pos) noexcept {
    if (!slot.has_sound) {
        return;
    }
    const auto& au = node.audio;
    const float min_dist = std::clamp(std::isfinite(au.min_distance) ? au.min_distance : 2.0f, 0.1f, 500.0f);
    const float max_dist = std::max(
        min_dist + 0.1f,
        std::clamp(std::isfinite(au.max_distance) ? au.max_distance : 45.0f, 0.2f, 2000.0f));
    const float vol = node.active ? std::clamp(std::isfinite(au.volume) ? au.volume : 1.0f, 0.0f, 4.0f) : 0.0f;
    const float pitch = std::clamp(std::isfinite(au.pitch) ? au.pitch : 1.0f, 0.1f, 4.0f);

    ma_sound_set_spatialization_enabled(&slot.sound, au.spatialized ? MA_TRUE : MA_FALSE);
    ma_sound_set_position(&slot.sound, world_pos.x, world_pos.y, world_pos.z);
    ma_sound_set_min_distance(&slot.sound, min_dist);
    ma_sound_set_max_distance(&slot.sound, max_dist);
    ma_sound_set_looping(&slot.sound, au.looping ? MA_TRUE : MA_FALSE);
    ma_sound_set_pitch(&slot.sound, pitch);
    ma_sound_set_volume(&slot.sound, vol);
}

}  // namespace detail

struct AudioEngine::Impl {
    ma_context null_context{};
    bool has_null_context{false};
    ma_engine engine{};
    bool engine_initialized{false};
    bool using_null_backend{false};

    float master_volume{1.0f};
    bool muted{false};

    void* log_user_data{nullptr};
    void (*log_fn)(void* user, IrigeLogLevel level, const char* msg) noexcept{nullptr};

    std::array<detail::SoundSlot, kMaxAudioSources> slots{};

    void emit_log(IrigeLogLevel level, const char* msg) const noexcept {
        if (msg && log_fn) {
            log_fn(log_user_data, level, msg);
        }
    }

    detail::SoundSlot* find_slot(scene::NodeId node_id) noexcept {
        for (detail::SoundSlot& s : slots) {
            if (s.node_id == node_id) {
                return &s;
            }
        }
        return nullptr;
    }

    const detail::SoundSlot* find_slot(scene::NodeId node_id) const noexcept {
        for (const detail::SoundSlot& s : slots) {
            if (s.node_id == node_id) {
                return &s;
            }
        }
        return nullptr;
    }

    detail::SoundSlot* find_or_alloc_slot(scene::NodeId node_id) noexcept {
        if (node_id == scene::kInvalidNodeId) {
            return nullptr;
        }
        if (detail::SoundSlot* existing = find_slot(node_id)) {
            return existing;
        }
        for (detail::SoundSlot& s : slots) {
            if (s.node_id == scene::kInvalidNodeId && !s.has_sound) {
                s.node_id = node_id;
                return &s;
            }
        }
        return nullptr;
    }

    void sync_master_gain() noexcept {
        if (!engine_initialized) {
            return;
        }
        const float effective = muted ? 0.0f : std::clamp(master_volume, 0.0f, 2.0f);
        ma_engine_set_volume(&engine, effective);
    }
};

}  // namespace irige::audio
