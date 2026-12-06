#ifndef IRIGE_SCRIPT_API_H
#define IRIGE_SCRIPT_API_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Stable ABI revision for native hot-reloadable Irige scripts. */
#define IRIGE_SCRIPT_ABI_VERSION 1u

/** Exported symbol name expected in every native script shared library. */
#define IRIGE_SCRIPT_ENTRY_SYMBOL "irige_script_entry"

#if defined(_WIN32) || defined(__CYGWIN__)
#  define IRIGE_SCRIPT_EXPORT __declspec(dllexport)
#else
#  define IRIGE_SCRIPT_EXPORT __attribute__((visibility("default")))
#endif

/** Engine output console severity levels. */
typedef enum IrigeLogLevel {
    IRIGE_LOG_INFO = 0,
    IRIGE_LOG_WARN = 1,
    IRIGE_LOG_ERROR = 2
} IrigeLogLevel;

/** Opaque scene node identifier (0 denotes an invalid node). */
typedef uint64_t IrigeNodeId;

/** 3D vector transferred across the C11 script ABI boundary. */
typedef struct IrigeVec3 {
    float x;
    float y;
    float z;
} IrigeVec3;

/** Euler transform (degrees) transferred across the C11 script ABI boundary. */
typedef struct IrigeTransform {
    IrigeVec3 position;
    IrigeVec3 rotation_deg;
    IrigeVec3 scale;
} IrigeTransform;

/** Engine callbacks exposed to native Rust and C++20 scripts. */
typedef struct IrigeEngineAPI {
    void* ctx;

    void (*log)(void* ctx, IrigeLogLevel level, const char* message);

    IrigeNodeId (*find_node)(void* ctx, const char* name);
    int (*get_node_transform)(void* ctx, IrigeNodeId node_id, IrigeTransform* out_transform);
    int (*set_node_transform)(void* ctx, IrigeNodeId node_id, const IrigeTransform* transform);

    float (*get_sun_angle)(void* ctx);
    void (*set_sun_angle)(void* ctx, float angle_radians);

    uint32_t (*get_entity_count)(void* ctx);
    uint32_t (*spawn_swarm)(void* ctx, uint32_t count);

    int (*get_character_grounded)(void* ctx, IrigeNodeId node_id);
    int (*apply_character_impulse)(void* ctx, IrigeNodeId node_id, const IrigeVec3* impulse);

    int (*play_audio_node)(void* ctx, int32_t node_id);
    int (*stop_audio_node)(void* ctx, int32_t node_id);
    int (*set_audio_volume)(void* ctx, int32_t node_id, float volume);

    int (*play_animation)(void* ctx, int32_t node_id, int32_t clip_index, float crossfade_sec);
} IrigeEngineAPI;

/** Lifecycle vtable returned by irige_script_entry() in every script library. */
typedef struct IrigeScriptVTable {
    uint32_t abi_version;
    const char* script_name;

    void* (*on_ready)(const IrigeEngineAPI* api, IrigeNodeId self_node);
    void (*on_update)(void* script_state, const IrigeEngineAPI* api, IrigeNodeId self_node, float dt);
    void (*on_shutdown)(void* script_state, const IrigeEngineAPI* api, IrigeNodeId self_node);
} IrigeScriptVTable;

typedef const IrigeScriptVTable* (*IrigeScriptEntryFn)(void);

#ifdef __cplusplus
}
#endif

#endif /* IRIGE_SCRIPT_API_H */
