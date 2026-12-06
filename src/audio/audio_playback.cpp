#include "audio/audio_internal.hpp"

namespace irige::audio {

void AudioEngine::clear_sources() noexcept {
    if (!impl_) {
        return;
    }
    for (detail::SoundSlot& slot : impl_->slots) {
        detail::release_slot(slot);
    }
}

bool AudioEngine::play_node(scene::NodeId node_id) noexcept {
    if (!impl_ || !impl_->engine_initialized) {
        return false;
    }
    detail::SoundSlot* slot = impl_->find_slot(node_id);
    if (!slot || !slot->has_sound) {
        return false;
    }
    if (!slot->is_paused) {
        ma_sound_seek_to_pcm_frame(&slot->sound, 0u);
    }
    slot->is_paused = false;
    return ma_sound_start(&slot->sound) == MA_SUCCESS;
}

bool AudioEngine::pause_node(scene::NodeId node_id) noexcept {
    if (!impl_ || !impl_->engine_initialized) {
        return false;
    }
    detail::SoundSlot* slot = impl_->find_slot(node_id);
    if (!slot || !slot->has_sound) {
        return false;
    }
    if (ma_sound_is_playing(&slot->sound) == MA_TRUE) {
        ma_sound_stop(&slot->sound);
        slot->is_paused = true;
    }
    return true;
}

bool AudioEngine::stop_node(scene::NodeId node_id) noexcept {
    if (!impl_ || !impl_->engine_initialized) {
        return false;
    }
    detail::SoundSlot* slot = impl_->find_slot(node_id);
    if (!slot || !slot->has_sound) {
        return false;
    }
    ma_sound_stop(&slot->sound);
    ma_sound_seek_to_pcm_frame(&slot->sound, 0u);
    slot->is_paused = false;
    return true;
}

bool AudioEngine::set_node_volume(scene::NodeId node_id, float volume) noexcept {
    if (!impl_ || !impl_->engine_initialized || !std::isfinite(volume)) {
        return false;
    }
    detail::SoundSlot* slot = impl_->find_slot(node_id);
    if (!slot || !slot->has_sound) {
        return false;
    }
    ma_sound_set_volume(&slot->sound, std::clamp(volume, 0.0f, 4.0f));
    return true;
}

void AudioEngine::start_autoplay(const scene::Scene& scene) noexcept {
    if (!impl_ || !impl_->engine_initialized) {
        return;
    }
    for (const scene::SceneNode& node : scene.nodes()) {
        if (node.active && node.type == scene::NodeType::AudioSource3D && node.audio.autoplay) {
            play_node(node.id);
        }
    }
}

void AudioEngine::pause_all() noexcept {
    if (!impl_ || !impl_->engine_initialized) {
        return;
    }
    for (detail::SoundSlot& slot : impl_->slots) {
        if (slot.has_sound && ma_sound_is_playing(&slot.sound) == MA_TRUE) {
            ma_sound_stop(&slot.sound);
            slot.is_paused = true;
        }
    }
}

void AudioEngine::resume_all() noexcept {
    if (!impl_ || !impl_->engine_initialized) {
        return;
    }
    for (detail::SoundSlot& slot : impl_->slots) {
        if (slot.has_sound && slot.is_paused) {
            slot.is_paused = false;
            ma_sound_start(&slot.sound);
        }
    }
}

void AudioEngine::stop_all() noexcept {
    if (!impl_ || !impl_->engine_initialized) {
        return;
    }
    for (detail::SoundSlot& slot : impl_->slots) {
        if (slot.has_sound) {
            ma_sound_stop(&slot.sound);
            ma_sound_seek_to_pcm_frame(&slot.sound, 0u);
            slot.is_paused = false;
        }
    }
}

void AudioEngine::update(
    const scene::Scene& scene,
    const glm::vec3& listener_pos,
    const glm::vec3& listener_fwd,
    const glm::vec3& listener_up) noexcept {
    if (!impl_ || !impl_->engine_initialized) {
        return;
    }

    const glm::vec3 pos = std::isfinite(listener_pos.x) && std::isfinite(listener_pos.y) &&
                                  std::isfinite(listener_pos.z)
        ? listener_pos
        : glm::vec3{0.0f};
    const glm::vec3 fwd = detail::safe_normalize(listener_fwd, glm::vec3{0.0f, 0.0f, -1.0f});
    const glm::vec3 up = detail::safe_normalize(listener_up, glm::vec3{0.0f, 1.0f, 0.0f});

    ma_engine_listener_set_position(&impl_->engine, 0u, pos.x, pos.y, pos.z);
    ma_engine_listener_set_direction(&impl_->engine, 0u, fwd.x, fwd.y, fwd.z);
    ma_engine_listener_set_world_up(&impl_->engine, 0u, up.x, up.y, up.z);

    for (const scene::SceneNode& node : scene.nodes()) {
        if (node.type != scene::NodeType::AudioSource3D) {
            continue;
        }
        detail::SoundSlot* slot = impl_->find_slot(node.id);
        if (!slot || !slot->has_sound) {
            continue;
        }
        if (!node.active && ma_sound_is_playing(&slot->sound) == MA_TRUE) {
            ma_sound_stop(&slot->sound);
            slot->is_paused = false;
        }
        const glm::mat4 world = scene.world_matrix(node.id);
        detail::apply_node_params(*slot, node, glm::vec3(world[3]));
    }
}

bool AudioEngine::is_node_playing(scene::NodeId node_id) const noexcept {
    if (!impl_ || !impl_->engine_initialized) {
        return false;
    }
    const detail::SoundSlot* slot = impl_->find_slot(node_id);
    if (!slot || !slot->has_sound || slot->is_paused) {
        return false;
    }
    return ma_sound_is_playing(&slot->sound) == MA_TRUE;
}

bool AudioEngine::is_node_loaded(scene::NodeId node_id) const noexcept {
    if (!impl_) {
        return false;
    }
    const detail::SoundSlot* slot = impl_->find_slot(node_id);
    return slot != nullptr && slot->has_sound;
}

bool AudioEngine::is_node_failed(scene::NodeId node_id) const noexcept {
    if (!impl_) {
        return false;
    }
    const detail::SoundSlot* slot = impl_->find_slot(node_id);
    return slot != nullptr && slot->failed_load;
}

std::size_t AudioEngine::loaded_source_count() const noexcept {
    if (!impl_) {
        return 0u;
    }
    std::size_t count = 0u;
    for (const detail::SoundSlot& s : impl_->slots) {
        if (s.has_sound) {
            ++count;
        }
    }
    return count;
}

std::size_t AudioEngine::playing_source_count() const noexcept {
    if (!impl_ || !impl_->engine_initialized) {
        return 0u;
    }
    std::size_t count = 0u;
    for (const detail::SoundSlot& s : impl_->slots) {
        if (s.has_sound && !s.is_paused && ma_sound_is_playing(&s.sound) == MA_TRUE) {
            ++count;
        }
    }
    return count;
}

}  // namespace irige::audio
