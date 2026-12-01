#ifndef IRIGE_C_API_H
#define IRIGE_C_API_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Stable ABI revision for the Irige C11 boundary. */
#define IRIGE_C_ABI_VERSION 1u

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

#ifdef __cplusplus
}
#endif

#endif /* IRIGE_C_API_H */
