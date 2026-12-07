#ifndef IRIGE_C_API_H
#define IRIGE_C_API_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Stable ABI revision for the Irige C11 boundary. */
#define IRIGE_C_ABI_VERSION 1u

/** Fixed upper bound on entities per Rust SoA ECS world. */
#define IRIGE_ECS_MAX_ENTITIES 65536u

/** Number of procedural mesh buckets in the Stage 3 megabuffer. */
#define IRIGE_ECS_MESH_COUNT 3u

/** Number of LOD tiers packed per procedural mesh family. */
#define IRIGE_ECS_LOD_COUNT 3u

/** Fixed upper bound on static OBB colliders in IrigePhysicsWorld. */
#define IRIGE_PHYSICS_MAX_COLLIDERS 1024u

/** Semantic version and ABI identifier returned by irige_core. */
typedef struct IrigeVersion {
    uint32_t major;
    uint32_t minor;
    uint32_t patch;
    uint32_t abi_version;
} IrigeVersion;

/** Static build identity and core backend diagnostics. */
typedef struct IrigeEngineProbe {
    IrigeVersion version;
    const char* engine_name;     /**< Static null-terminated UTF-8 engine label. */
    const char* core_backend;    /**< Static null-terminated UTF-8 core backend label. */
    uint32_t pointer_width_bits; /**< Host pointer width (32 or 64). */
    uint32_t is_debug_build;     /**< Non-zero when built with debug assertions. */
} IrigeEngineProbe;

/** Parameters governing deterministic procedural alpine terrain synthesis. */
typedef struct IrigeTerrainParams {
    float world_size;
    float max_height;
    uint32_t seed;
    uint32_t octaves;
} IrigeTerrainParams;

/** Per-frame timing and smoothed FPS telemetry state. */
typedef struct IrigeTelemetryProbe {
    uint64_t frame_index;
    double raw_frame_ms;
    double smoothed_frame_ms;
    double smoothed_fps;
} IrigeTelemetryProbe;

/** Opaque handle to a pre-allocated Rust Structure-of-Arrays (SoA) ECS world. */
typedef struct IrigeEcsWorld IrigeEcsWorld;

/** Tightly packed 80-byte GPU per-instance payload matching GLSL std430 layout. */
typedef struct IrigeInstanceData {
    float model[16];
    float color_roughness[4];
} IrigeInstanceData;

/** Compact 48-byte raw entity descriptor for GPU compute culling & LOD compaction. */
typedef struct IrigeGpuRawInstance {
    float pos_scale[4];
    float color_roughness[4];
    float yaw_mesh_radius_flags[4];
} IrigeGpuRawInstance;

/** Contiguous per-mesh instance slice produced by irige_ecs_cull_and_pack(). */
typedef struct IrigeDrawBucket {
    uint32_t base_instance;
    uint32_t instance_count;
} IrigeDrawBucket;

/** Returns the semantic version and C ABI version of irige_core. */
IrigeVersion irige_core_version(void);

/** Returns static engine identity, core backend metadata, and build profile flags. */
IrigeEngineProbe irige_core_probe(void);

/** Deterministic 64-bit SplitMix64 avalanche hash. */
uint64_t irige_hash_u64(uint64_t value);

/** Deterministic 2D integer lattice hash normalized to [0.0, 1.0). */
float irige_hash_2d(int32_t x, int32_t z, uint32_t seed);

/** Deterministic 2D smooth value noise in [0.0, 1.0). */
float irige_noise_value_2d(float x, float z, uint32_t seed);

/** Deterministic 2D fractal Brownian motion (FBM) value noise. */
float irige_noise_fbm_2d(float x, float z, uint32_t seed, uint32_t octaves);

/** Deterministic 2D ridged multifractal FBM noise for alpine ridges and peaks. */
float irige_noise_ridged_fbm_2d(float x, float z, uint32_t seed, uint32_t octaves);

/**
 * Evaluates deterministic procedural alpine/highland terrain elevation at world (x, z).
 * If params is NULL or has non-positive dimensions, engine defaults are applied.
 */
float irige_terrain_sample_height(float x, float z, const IrigeTerrainParams* params);

/**
 * Updates smoothed frame-time and FPS telemetry in place using an exponential moving average.
 * Safe no-op if probe is NULL.
 */
void irige_telemetry_update(IrigeTelemetryProbe* probe, double frame_seconds);

/**
 * Allocates a fixed-capacity Rust SoA ECS world once (0 passes -> IRIGE_ECS_MAX_ENTITIES;
 * clamped to IRIGE_ECS_MAX_ENTITIES). Must be released with irige_ecs_destroy().
 */
IrigeEcsWorld* irige_ecs_create(uint32_t capacity);

/** Frees a Rust SoA ECS world created by irige_ecs_create(). Safe no-op on NULL. */
void irige_ecs_destroy(IrigeEcsWorld* world);

/** Clears all entities without freeing backing SoA capacity (zero heap allocations). */
void irige_ecs_clear(IrigeEcsWorld* world);

/** Copies all active entities from src into pre-allocated dst without heap allocation. */
void irige_ecs_copy(IrigeEcsWorld* dst, const IrigeEcsWorld* src);

/** Returns the active entity count in world (0 if NULL). */
uint32_t irige_ecs_count(const IrigeEcsWorld* world);

/** Returns the pre-allocated capacity of world (0 if NULL). */
uint32_t irige_ecs_capacity(const IrigeEcsWorld* world);

/**
 * Deterministically clears and spawns up to target_count entities distributed across the terrain
 * with varied mesh_id (0..2), scale, PBR albedo/roughness, and initial velocity.
 * Performs zero heap allocations when target_count <= capacity.
 */
uint32_t irige_ecs_spawn_grid(
    IrigeEcsWorld* world,
    uint32_t target_count,
    float terrain_world_size,
    float terrain_max_height,
    uint32_t terrain_seed,
    uint32_t terrain_octaves,
    uint32_t spawn_seed);

/**
 * Rebuilds/synchronizes the pre-baked 256x256 L2-cached heightmap inside `world`
 * only when terrain_world_size, terrain_max_height, terrain_seed, or terrain_octaves changed.
 * Performs zero heap allocations. Safe no-op if world is NULL.
 */
void irige_ecs_sync_heightmap(
    IrigeEcsWorld* world,
    float terrain_world_size,
    float terrain_max_height,
    uint32_t terrain_seed,
    uint32_t terrain_octaves);

/**
 * Advances horizontal simulation, boundary steering, and terrain-height grounding in Rust
 * with zero heap allocations and zero per-entity FFI overhead.
 */
void irige_ecs_step(
    IrigeEcsWorld* world,
    float dt,
    float half_extent,
    float sim_speed,
    float terrain_world_size,
    float terrain_max_height,
    uint32_t terrain_seed);

/**
 * Runs 6-plane sphere frustum culling in Rust, groups visible instances contiguously by mesh_id,
 * writes packed 80-byte IrigeInstanceData payloads into out_instances, and fills out_buckets.
 * Performs zero heap allocations. Returns the total visible packed instance count.
 */
uint32_t irige_ecs_cull_and_pack(
    const IrigeEcsWorld* world,
    const float frustum_planes[24],
    uint8_t enable_culling,
    IrigeInstanceData* out_instances,
    uint32_t out_capacity,
    IrigeDrawBucket* out_buckets,
    uint32_t bucket_count);

/**
 * Packs active ECS entities as compact 48-byte raw GPU descriptors (`out_buf`) without CPU culling
 * or matrix construction so an OpenGL 4.5 compute pass can cull, select LODs, and compact on GPU.
 * Performs zero heap allocations. Returns the number of packed entities.
 */
uint32_t irige_ecs_pack_raw_instances(
    const IrigeEcsWorld* world,
    IrigeGpuRawInstance* out_buf,
    uint32_t capacity);

/** Opaque handle to a pre-allocated Rust 2D Spatial-Hash physics world. */
typedef struct IrigePhysicsWorld IrigePhysicsWorld;

/** Per-step character controller inputs transferred across C11 ABI. */
typedef struct IrigeCharacterInput {
    float move_dir_xz[2];
    float dt;
    float move_speed;
    float sprint_speed;
    float jump_velocity;
    float gravity;
    float max_slope_deg;
    float capsule_radius;
    float capsule_height;
    float terrain_world_size;
    float terrain_max_height;
    uint32_t terrain_seed;
    uint32_t terrain_octaves;
    uint8_t jump_pressed;
    uint8_t sprint;
    uint8_t reserved0;
    uint8_t reserved1;
} IrigeCharacterInput;

/** Persistent character controller state updated in place by irige_physics_step_character(). */
typedef struct IrigeCharacterState {
    float position[3];
    float velocity[3];
    float floor_normal[3];
    float coyote_timer;
    uint8_t is_grounded;
    uint8_t on_steep_slope;
    uint8_t reserved0;
    uint8_t reserved1;
} IrigeCharacterState;

/** Allocates a fixed-capacity Rust Spatial-Hash physics world (0 -> IRIGE_PHYSICS_MAX_COLLIDERS). */
IrigePhysicsWorld* irige_physics_create(uint32_t capacity);

/** Frees an IrigePhysicsWorld created by irige_physics_create(). Safe no-op on NULL. */
void irige_physics_destroy(IrigePhysicsWorld* world);

/** Clears all static colliders and resets the spatial hash grid without freeing capacity. */
void irige_physics_clear_colliders(IrigePhysicsWorld* world);

/** Returns the active static collider count in world (0 if NULL). */
uint32_t irige_physics_collider_count(const IrigePhysicsWorld* world);

/**
 * Adds a world-space OBB collider into the pre-allocated collider store (zero heap allocations).
 * `basis` stores a column-major 3x3 rotation matrix `[c0.xyz, c1.xyz, c2.xyz]`.
 * Returns 1 on success, 0 if world is NULL, full, or invalid extents are supplied.
 */
int irige_physics_add_obb_collider(
    IrigePhysicsWorld* world,
    const float center[3],
    const float half_extents[3],
    const float basis[9]);

/** Rebuilds the pre-allocated 2D Spatial Hash Grid in place with zero heap allocations. */
void irige_physics_rebuild_grid(IrigePhysicsWorld* world);

/**
 * Rebuilds/synchronizes the pre-baked 256x256 L2-cached heightmap inside `world`
 * only when terrain_world_size, terrain_max_height, terrain_seed, or terrain_octaves changed.
 * Performs zero heap allocations. Safe no-op if world is NULL.
 */
void irige_physics_sync_heightmap(
    IrigePhysicsWorld* world,
    float terrain_world_size,
    float terrain_max_height,
    uint32_t terrain_seed,
    uint32_t terrain_octaves);

/**
 * Advances a CharacterBody3D capsule against deterministic Rust terrain height/slopes
 * and spatial-hash static OBB colliders using iterative move-and-slide depenetration.
 */
void irige_physics_step_character(
    const IrigePhysicsWorld* world,
    const IrigeCharacterInput* input,
    IrigeCharacterState* io_state);

/**
 * Casts a collision-aware spring-arm probe ray from `origin` along `dir` up to `max_distance`
 * against both deterministic terrain and spatial-hash OBB colliders, returning a clamped safe distance.
 */
float irige_physics_raycast_spring_arm(
    const IrigePhysicsWorld* world,
    const float origin[3],
    const float dir[3],
    float max_distance,
    float probe_radius,
    float terrain_world_size,
    float terrain_max_height,
    uint32_t terrain_seed,
    uint32_t terrain_octaves);

#ifdef __cplusplus
}
#endif

#endif /* IRIGE_C_API_H */
