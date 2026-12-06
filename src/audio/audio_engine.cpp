#include "audio/audio_internal.hpp"

#include <cstdio>
#include <new>

namespace irige::audio {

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
        if (detail::SoundSlot* old_slot = impl_->find_slot(node.id)) {
            detail::release_slot(*old_slot);
        }
        return false;
    }

    const std::string_view raw_path(node.audio.audio_path);
    if (raw_path.empty() || resolved_path.empty()) {
        if (detail::SoundSlot* existing = impl_->find_slot(node.id)) {
            detail::release_slot(*existing);
        }
        return false;
    }

    detail::SoundSlot* existing = impl_->find_slot(node.id);
    if (existing &&
        std::string_view(existing->raw_path) == raw_path &&
        std::string_view(existing->resolved_path) == resolved_path) {
        if (existing->has_sound) {
            detail::apply_node_params(*existing, node, node.transform.position);
            return true;
        }
        if (existing->failed_load) {
            return false;
        }
    }

    detail::SoundSlot* slot = existing ? existing : impl_->find_or_alloc_slot(node.id);
    if (!slot) {
        impl_->emit_log(IRIGE_LOG_WARN, "[Audio] AudioSource3D slot capacity reached (max 64)");
        return false;
    }

    detail::release_slot(*slot);
    slot->node_id = node.id;
    detail::copy_cstr(slot->raw_path, sizeof(slot->raw_path), raw_path);
    detail::copy_cstr(slot->resolved_path, sizeof(slot->resolved_path), resolved_path);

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
    detail::apply_node_params(*slot, node, node.transform.position);
    return true;
}

void AudioEngine::prune_missing_nodes(const scene::Scene& scene) noexcept {
    if (!impl_) {
        return;
    }
    for (detail::SoundSlot& slot : impl_->slots) {
        if (slot.node_id == scene::kInvalidNodeId && !slot.has_sound) {
            continue;
        }
        const scene::SceneNode* node = scene.find_node(slot.node_id);
        if (!node || node->type != scene::NodeType::AudioSource3D) {
            detail::release_slot(slot);
        }
    }
}

}  // namespace irige::audio
