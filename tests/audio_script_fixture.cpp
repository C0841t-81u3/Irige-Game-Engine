#include "irige/script_api.h"

namespace {

void* on_ready(const IrigeEngineAPI* api, IrigeNodeId self_node) {
    if (!api) {
        return nullptr;
    }
    IrigeNodeId target = self_node;
    if (target == 0 && api->find_node) {
        target = api->find_node(api->ctx, "BeaconAudio");
    }
    if (target != 0) {
        const int32_t id32 = static_cast<int32_t>(target);
        if (api->set_audio_volume) {
            api->set_audio_volume(api->ctx, id32, 0.42f);
        }
        if (api->play_audio_node) {
            api->play_audio_node(api->ctx, id32);
        }
    }
    return nullptr;
}

void on_update(void* /*state*/, const IrigeEngineAPI* /*api*/, IrigeNodeId /*self_node*/, float /*dt*/) {}

void on_shutdown(void* /*state*/, const IrigeEngineAPI* api, IrigeNodeId self_node) {
    if (api && self_node != 0 && api->stop_audio_node) {
        api->stop_audio_node(api->ctx, static_cast<int32_t>(self_node));
    }
}

}  // namespace

extern "C" IRIGE_SCRIPT_EXPORT const IrigeScriptVTable* irige_script_entry(void) {
    static const IrigeScriptVTable vtable{
        IRIGE_SCRIPT_ABI_VERSION,
        "audio_script_fixture",
        on_ready,
        on_update,
        on_shutdown,
    };
    return &vtable;
}
