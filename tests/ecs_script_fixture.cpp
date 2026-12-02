#include "irige/script_api.h"

namespace {

void* on_ready(const IrigeEngineAPI* api, IrigeNodeId /*self_node*/) {
    if (api && api->get_entity_count && api->spawn_swarm) {
        const uint32_t before = api->get_entity_count(api->ctx);
        if (before > 0u) {
            api->spawn_swarm(api->ctx, 512u);
        }
    }
    return nullptr;
}

void on_update(void* /*state*/, const IrigeEngineAPI* /*api*/, IrigeNodeId /*self_node*/, float /*dt*/) {}

void on_shutdown(void* /*state*/, const IrigeEngineAPI* /*api*/, IrigeNodeId /*self_node*/) {}

}  // namespace

extern "C" IRIGE_SCRIPT_EXPORT const IrigeScriptVTable* irige_script_entry(void) {
    static const IrigeScriptVTable vtable{
        IRIGE_SCRIPT_ABI_VERSION,
        "ecs_script_fixture",
        on_ready,
        on_update,
        on_shutdown,
    };
    return &vtable;
}
