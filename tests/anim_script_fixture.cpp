#include "irige/script_api.h"

namespace {

void* on_ready(const IrigeEngineAPI* api, IrigeNodeId self_node) {
    if (!api || !api->play_animation) {
        return nullptr;
    }
    IrigeNodeId target = self_node;
    if (target == 0 && api->find_node) {
        target = api->find_node(api->ctx, "AnimatedProp");
    }
    if (target != 0) {
        api->play_animation(api->ctx, static_cast<int32_t>(target), 1, 0.25f);
    }
    return nullptr;
}

void on_update(void* /*state*/, const IrigeEngineAPI* /*api*/, IrigeNodeId /*self_node*/, float /*dt*/) {}

void on_shutdown(void* /*state*/, const IrigeEngineAPI* /*api*/, IrigeNodeId /*self_node*/) {}

}  // namespace

extern "C" IRIGE_SCRIPT_EXPORT const IrigeScriptVTable* irige_script_entry(void) {
    static const IrigeScriptVTable vtable{
        IRIGE_SCRIPT_ABI_VERSION,
        "anim_script_fixture",
        on_ready,
        on_update,
        on_shutdown,
    };
    return &vtable;
}
