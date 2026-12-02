#include "irige/script_api.h"

#include <cmath>
#include <new>

namespace {

struct CameraBobState {
    float phase{0.0f};
    float frequency{2.4f};
    float amplitude{0.65f};
};

void* on_ready(const IrigeEngineAPI* api, IrigeNodeId /*self_node*/) {
    if (api && api->log) {
        api->log(api->ctx, IRIGE_LOG_INFO, "[C++20/cpp_camera_bob] Ready - vertical oscillation active");
    }
    return new (std::nothrow) CameraBobState{};
}

void on_update(void* script_state, const IrigeEngineAPI* api, IrigeNodeId self_node, float dt) {
    if (!script_state || !api || !std::isfinite(dt) || dt <= 0.0f) {
        return;
    }
    if (!api->get_node_transform || !api->set_node_transform) {
        return;
    }

    auto* state = static_cast<CameraBobState*>(script_state);
    IrigeNodeId target = self_node;
    if (target == 0 && api->find_node) {
        target = api->find_node(api->ctx, "MainCamera");
    }
    if (target == 0) {
        return;
    }

    IrigeTransform xform{};
    if (!api->get_node_transform(api->ctx, target, &xform)) {
        return;
    }

    const float prev_sin = std::sin(state->phase);
    state->phase += state->frequency * dt;
    const float next_sin = std::sin(state->phase);
    constexpr float kTwoPi = 6.28318530717958647692f;
    if (state->phase >= kTwoPi) {
        state->phase = std::fmod(state->phase, kTwoPi);
    }
    xform.position.y += (next_sin - prev_sin) * state->amplitude;

    api->set_node_transform(api->ctx, target, &xform);
}

void on_shutdown(void* script_state, const IrigeEngineAPI* api, IrigeNodeId /*self_node*/) {
    if (api && api->log) {
        api->log(api->ctx, IRIGE_LOG_INFO, "[C++20/cpp_camera_bob] Shutdown");
    }
    delete static_cast<CameraBobState*>(script_state);
}

}  // namespace

extern "C" IRIGE_SCRIPT_EXPORT const IrigeScriptVTable* irige_script_entry(void) {
    static const IrigeScriptVTable vtable{
        IRIGE_SCRIPT_ABI_VERSION,
        "cpp_camera_bob",
        on_ready,
        on_update,
        on_shutdown,
    };
    return &vtable;
}
