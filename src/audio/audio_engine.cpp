#include "audio/audio_engine.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>

#include <miniaudio.h>

namespace irige::audio {

namespace {

void copy_cstr(char* dst, std::size_t cap, std::string_view src) noexcept {
    if (cap == 0) {
        return;
    }
    const std::size_t n = std::min(src.size(), cap - 1u);
    if (n > 0) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

glm::vec3 safe_normalize(const glm::vec3& v, const glm::vec3& fallback) noexcept {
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

void release_slot(SoundSlot& slot) noexcept {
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

void apply_node_params(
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

}  // namespace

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

    std::array<SoundSlot, kMaxAudioSources> slots{};

    void emit_log(IrigeLogLevel level, const char* msg) const noexcept {
        if (msg && log_fn) {
            log_fn(log_user_data, level, msg);
        }
    }

    SoundSlot* find_slot(scene::NodeId node_id) noexcept {
        for (SoundSlot& s : slots) {
            if (s.node_id == node_id) {
                return &s;
            }
        }
        return nullptr;
    }

    const SoundSlot* find_slot(scene::NodeId node_id) const noexcept {
        for (const SoundSlot& s : slots) {
            if (s.node_id == node_id) {
                return &s;
            }
        }
        return nullptr;
    }

    SoundSlot* find_or_alloc_slot(scene::NodeId node_id) noexcept {
        if (node_id == scene::kInvalidNodeId) {
            return nullptr;
        }
        if (SoundSlot* existing = find_slot(node_id)) {
            return existing;
        }
        for (SoundSlot& s : slots) {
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

AudioEngine::AudioEngine() noexcept = default;

AudioEngine::~AudioEngine() {
    shutdown();
}

bool AudioEngine::init(const AudioEngineInitDesc& desc) {
    shutdown();

    auto impl = std::make_unique<Impl>();
    impl->log_user_data = desc.log_user_data;
    impl->log_fn = desc.log_fn;

    bool init_ok = false;
    if (!desc.force_null_backend) {
        ma_engine_config cfg = ma_engine_config_init();
        cfg.listenerCount = 1u;
        if (ma_engine_init(&cfg, &impl->engine) == MA_SUCCESS) {
            impl->engine_initialized = true;
            impl->using_null_backend = false;
            init_ok = true;
        }
    }

    if (!init_ok) {
        const ma_backend null_backends[] = {ma_backend_null};
        ma_context_config ctx_cfg = ma_context_config_init();
        if (ma_context_init(null_backends, 1u, &ctx_cfg, &impl->null_context) == MA_SUCCESS) {
            impl->has_null_context = true;
            ma_engine_config cfg = ma_engine_config_init();
            cfg.pContext = &impl->null_context;
            cfg.channels = 2u;
            cfg.sampleRate = 48000u;
            cfg.listenerCount = 1u;
            if (ma_engine_init(&cfg, &impl->engine) == MA_SUCCESS) {
                impl->engine_initialized = true;
                impl->using_null_backend = true;
                init_ok = true;
            }
        }
    }

    if (!init_ok) {
        if (impl->has_null_context) {
            ma_context_uninit(&impl->null_context);
            impl->has_null_context = false;
        }
        impl->emit_log(IRIGE_LOG_ERROR, "[Audio] Failed to initialize miniaudio engine and null fallback");
        return false;
    }

    impl_ = std::move(impl);
    impl_->sync_master_gain();
    impl_->emit_log(
        IRIGE_LOG_INFO,
        impl_->using_null_backend
            ? "[Audio] Initialized 3D audio engine (backend: Null / Headless)"
            : "[Audio] Initialized 3D audio engine (backend: OS Hardware)");
    return true;
}

void AudioEngine::shutdown() noexcept {
    if (!impl_) {
        return;
    }
    clear_sources();
    if (impl_->engine_initialized) {
        ma_engine_uninit(&impl_->engine);
        impl_->engine_initialized = false;
    }
    if (impl_->has_null_context) {
        ma_context_uninit(&impl_->null_context);
        impl_->has_null_context = false;
    }
    impl_.reset();
}

bool AudioEngine::is_initialized() const noexcept {
    return impl_ && impl_->engine_initialized;
}

bool AudioEngine::is_null_backend() const noexcept {
    return impl_ && impl_->using_null_backend;
}

void AudioEngine::set_master_volume(float volume) noexcept {
    if (!impl_ || !std::isfinite(volume)) {
        return;
    }
    impl_->master_volume = std::clamp(volume, 0.0f, 2.0f);
    impl_->sync_master_gain();
}

float AudioEngine::master_volume() const noexcept {
    return impl_ ? impl_->master_volume : 1.0f;
}

void AudioEngine::set_muted(bool muted) noexcept {
    if (!impl_) {
        return;
    }
    impl_->muted = muted;
    impl_->sync_master_gain();
}

bool AudioEngine::is_muted() const noexcept {
    return impl_ ? impl_->muted : false;
}

bool AudioEngine::sync_node_source(const scene::SceneNode& node, std::string_view resolved_path) {
    if (!impl_ || !impl_->engine_initialized) {
        return false;
    }
    if (node.type != scene::NodeType::AudioSource3D) {
        if (SoundSlot* old_slot = impl_->find_slot(node.id)) {
            release_slot(*old_slot);
        }
        return false;
    }

    const std::string_view raw_path(node.audio.audio_path);
    if (raw_path.empty() || resolved_path.empty()) {
        if (SoundSlot* existing = impl_->find_slot(node.id)) {
            release_slot(*existing);
        }
        return false;
    }

    SoundSlot* existing = impl_->find_slot(node.id);
    if (existing &&
        std::string_view(existing->raw_path) == raw_path &&
        std::string_view(existing->resolved_path) == resolved_path) {
        if (existing->has_sound) {
            apply_node_params(*existing, node, node.transform.position);
            return true;
        }
        if (existing->failed_load) {
            return false;
        }
    }

    SoundSlot* slot = existing ? existing : impl_->find_or_alloc_slot(node.id);
    if (!slot) {
        impl_->emit_log(IRIGE_LOG_WARN, "[Audio] AudioSource3D slot capacity reached (max 64)");
        return false;
    }

    release_slot(*slot);
    slot->node_id = node.id;
    copy_cstr(slot->raw_path, sizeof(slot->raw_path), raw_path);
    copy_cstr(slot->resolved_path, sizeof(slot->resolved_path), resolved_path);

    const ma_result res = ma_sound_init_from_file(
        &impl_->engine,
        slot->resolved_path,
        MA_SOUND_FLAG_DECODE,
        nullptr,
        nullptr,
        &slot->sound);
    if (res != MA_SUCCESS) {
        slot->failed_load = true;
        char msg[320];
        std::snprintf(msg, sizeof(msg), "[Audio] Failed to load audio clip '%.*s' (code %d)",
                      static_cast<int>(std::min<std::size_t>(raw_path.size(), 180u)),
                      raw_path.data(),
                      static_cast<int>(res));
        impl_->emit_log(IRIGE_LOG_WARN, msg);
        return false;
    }

    slot->has_sound = true;
    slot->failed_load = false;
    slot->is_paused = false;
    apply_node_params(*slot, node, node.transform.position);
    return true;
}

void AudioEngine::prune_missing_nodes(const scene::Scene& scene) noexcept {
    if (!impl_) {
        return;
    }
    for (SoundSlot& slot : impl_->slots) {
        if (slot.node_id == scene::kInvalidNodeId && !slot.has_sound) {
            continue;
        }
        const scene::SceneNode* node = scene.find_node(slot.node_id);
        if (!node || node->type != scene::NodeType::AudioSource3D) {
            release_slot(slot);
        }
    }
}

void AudioEngine::clear_sources() noexcept {
    if (!impl_) {
        return;
    }
    for (SoundSlot& slot : impl_->slots) {
        release_slot(slot);
    }
}

bool AudioEngine::play_node(scene::NodeId node_id) noexcept {
    if (!impl_ || !impl_->engine_initialized) {
        return false;
    }
    SoundSlot* slot = impl_->find_slot(node_id);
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
    SoundSlot* slot = impl_->find_slot(node_id);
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
    SoundSlot* slot = impl_->find_slot(node_id);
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
    SoundSlot* slot = impl_->find_slot(node_id);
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
    for (SoundSlot& slot : impl_->slots) {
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
    for (SoundSlot& slot : impl_->slots) {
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
    for (SoundSlot& slot : impl_->slots) {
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
    const glm::vec3 fwd = safe_normalize(listener_fwd, glm::vec3{0.0f, 0.0f, -1.0f});
    const glm::vec3 up = safe_normalize(listener_up, glm::vec3{0.0f, 1.0f, 0.0f});

    ma_engine_listener_set_position(&impl_->engine, 0u, pos.x, pos.y, pos.z);
    ma_engine_listener_set_direction(&impl_->engine, 0u, fwd.x, fwd.y, fwd.z);
    ma_engine_listener_set_world_up(&impl_->engine, 0u, up.x, up.y, up.z);

    for (const scene::SceneNode& node : scene.nodes()) {
        if (node.type != scene::NodeType::AudioSource3D) {
            continue;
        }
        SoundSlot* slot = impl_->find_slot(node.id);
        if (!slot || !slot->has_sound) {
            continue;
        }
        if (!node.active && ma_sound_is_playing(&slot->sound) == MA_TRUE) {
            ma_sound_stop(&slot->sound);
            slot->is_paused = false;
        }
        const glm::mat4 world = scene.world_matrix(node.id);
        apply_node_params(*slot, node, glm::vec3(world[3]));
    }
}

bool AudioEngine::is_node_playing(scene::NodeId node_id) const noexcept {
    if (!impl_ || !impl_->engine_initialized) {
        return false;
    }
    const SoundSlot* slot = impl_->find_slot(node_id);
    if (!slot || !slot->has_sound || slot->is_paused) {
        return false;
    }
    return ma_sound_is_playing(&slot->sound) == MA_TRUE;
}

bool AudioEngine::is_node_loaded(scene::NodeId node_id) const noexcept {
    if (!impl_) {
        return false;
    }
    const SoundSlot* slot = impl_->find_slot(node_id);
    return slot != nullptr && slot->has_sound;
}

bool AudioEngine::is_node_failed(scene::NodeId node_id) const noexcept {
    if (!impl_) {
        return false;
    }
    const SoundSlot* slot = impl_->find_slot(node_id);
    return slot != nullptr && slot->failed_load;
}

std::size_t AudioEngine::loaded_source_count() const noexcept {
    if (!impl_) {
        return 0u;
    }
    std::size_t count = 0u;
    for (const SoundSlot& s : impl_->slots) {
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
    for (const SoundSlot& s : impl_->slots) {
        if (s.has_sound && !s.is_paused && ma_sound_is_playing(&s.sound) == MA_TRUE) {
            ++count;
        }
    }
    return count;
}

}  // namespace irige::audio
