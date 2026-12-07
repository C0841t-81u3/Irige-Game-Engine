//! Memory-safe, race-free core systems for Irige Game Engine.
//!
//! All public symbols in this crate conform to the stable C11 ABI defined in
//! `include/irige/c_api.h`.

use core::ffi::c_char;

mod culling;
mod ecs;
mod ffi_ecs;
mod heightmap;
mod physics;
mod pool;

pub use culling::{IrigeDrawBucket, IrigeGpuRawInstance, IrigeInstanceData};
pub use ecs::IrigeEcsWorld;
pub use ffi_ecs::*;
pub use physics::*;

/// Stable ABI revision matching `IRIGE_C_ABI_VERSION` in `include/irige/c_api.h`.
pub const C_ABI_VERSION: u32 = 1;

/// Fixed upper bound on entities per `IrigeEcsWorld` (`IRIGE_ECS_MAX_ENTITIES`).
pub const IRIGE_ECS_MAX_ENTITIES: u32 = 65_536;

/// Number of procedural mesh buckets in the Stage 3 megabuffer (`IRIGE_ECS_MESH_COUNT`).
pub const IRIGE_ECS_MESH_COUNT: u32 = 3;

/// Number of automatic LOD tiers per procedural mesh family (`IRIGE_ECS_LOD_COUNT`).
pub const IRIGE_ECS_LOD_COUNT: u32 = 3;

const DEFAULT_WORLD_SIZE: f32 = 360.0;
const DEFAULT_MAX_HEIGHT: f32 = 48.0;
pub(crate) const DEFAULT_SEED: u32 = 1337;
pub(crate) const DEFAULT_OCTAVES: u32 = 4;

const ENGINE_NAME_CSTR: &[u8] = b"Irige Game Engine\0";
const CORE_BACKEND_CSTR: &[u8] = b"Rust irige_core (C11 ABI)\0";

/// Semantic version and ABI identifier returned over the C11 boundary.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct IrigeVersion {
    pub major: u32,
    pub minor: u32,
    pub patch: u32,
    pub abi_version: u32,
}

/// Static engine identity and build configuration probe.
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct IrigeEngineProbe {
    pub version: IrigeVersion,
    pub engine_name: *const c_char,
    pub core_backend: *const c_char,
    pub pointer_width_bits: u32,
    pub is_debug_build: u32,
}

/// Parameters governing deterministic procedural alpine/highland terrain synthesis.
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct IrigeTerrainParams {
    pub world_size: f32,
    pub max_height: f32,
    pub seed: u32,
    pub octaves: u32,
}

/// Per-frame timing and smoothed FPS telemetry state.
#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct IrigeTelemetryProbe {
    pub frame_index: u64,
    pub raw_frame_ms: f64,
    pub smoothed_frame_ms: f64,
    pub smoothed_fps: f64,
}

#[inline]
fn smoothstep(t: f32) -> f32 {
    t * t * (3.0 - 2.0 * t)
}

#[inline]
fn hash_lattice_2d(x: i32, z: i32, seed: u32) -> f32 {
    let mut h = (x as u32)
        .wrapping_mul(374_761_393)
        .wrapping_add((z as u32).wrapping_mul(668_265_263))
        .wrapping_add(seed.wrapping_mul(1_442_695_041));
    h = (h ^ (h >> 13)).wrapping_mul(1_274_126_177);
    h ^= h >> 16;
    (h & 0x00FF_FFFF) as f32 / (0x0100_0000u32 as f32)
}

#[inline]
fn value_noise(x: f32, z: f32, seed: u32) -> f32 {
    let xf = x.floor();
    let zf = z.floor();
    let xi = xf as i32;
    let zi = zf as i32;
    let fx = smoothstep(x - xf);
    let fz = smoothstep(z - zf);

    let v00 = hash_lattice_2d(xi, zi, seed);
    let v10 = hash_lattice_2d(xi.wrapping_add(1), zi, seed);
    let v01 = hash_lattice_2d(xi, zi.wrapping_add(1), seed);
    let v11 = hash_lattice_2d(xi.wrapping_add(1), zi.wrapping_add(1), seed);

    let a = v00 + (v10 - v00) * fx;
    let b = v01 + (v11 - v01) * fx;
    a + (b - a) * fz
}

#[inline]
fn fbm_noise(x: f32, z: f32, seed: u32, octaves: u32) -> f32 {
    let mut sum = 0.0f32;
    let mut amp = 0.5f32;
    let mut freq = 1.0f32;
    let count = octaves.min(16);

    for i in 0..count {
        let oct_seed = seed.wrapping_add(i.wrapping_mul(97));
        sum += amp * value_noise(x * freq, z * freq, oct_seed);
        freq *= 2.04;
        amp *= 0.48;
    }
    sum
}

#[inline]
fn ridged_fbm_noise(x: f32, z: f32, seed: u32, octaves: u32) -> f32 {
    let mut sum = 0.0f32;
    let mut amp = 0.55f32;
    let mut freq = 1.0f32;
    let count = octaves.min(16);

    for i in 0..count {
        let oct_seed = seed.wrapping_add(i.wrapping_mul(131));
        let n = value_noise(x * freq, z * freq, oct_seed);
        let ridge = 1.0 - (2.0 * n - 1.0).abs();
        sum += amp * (ridge * ridge);
        freq *= 2.12;
        amp *= 0.45;
    }
    sum
}

/// Returns the semantic version and C ABI version of `irige_core`.
#[no_mangle]
pub extern "C" fn irige_core_version() -> IrigeVersion {
    IrigeVersion {
        major: 0,
        minor: 1,
        patch: 0,
        abi_version: C_ABI_VERSION,
    }
}

/// Returns static engine identity, core backend metadata, and build profile flags.
#[no_mangle]
pub extern "C" fn irige_core_probe() -> IrigeEngineProbe {
    IrigeEngineProbe {
        version: irige_core_version(),
        engine_name: ENGINE_NAME_CSTR.as_ptr().cast::<c_char>(),
        core_backend: CORE_BACKEND_CSTR.as_ptr().cast::<c_char>(),
        pointer_width_bits: (core::mem::size_of::<usize>() * 8) as u32,
        is_debug_build: u32::from(cfg!(debug_assertions)),
    }
}

/// Deterministic 64-bit SplitMix64 avalanche hash.
#[no_mangle]
pub extern "C" fn irige_hash_u64(mut value: u64) -> u64 {
    value = value.wrapping_add(0x9E37_79B9_7F4A_7C15);
    value = (value ^ (value >> 30)).wrapping_mul(0xBF58_476D_1CE4_E5B9);
    value = (value ^ (value >> 27)).wrapping_mul(0x94D0_49BB_1331_11EB);
    value ^ (value >> 31)
}

/// Deterministic 2D integer lattice hash normalized to `[0.0, 1.0)`.
#[no_mangle]
pub extern "C" fn irige_hash_2d(x: i32, z: i32, seed: u32) -> f32 {
    hash_lattice_2d(x, z, seed)
}

/// Deterministic 2D smooth value noise in `[0.0, 1.0)`.
#[no_mangle]
pub extern "C" fn irige_noise_value_2d(x: f32, z: f32, seed: u32) -> f32 {
    if !x.is_finite() || !z.is_finite() {
        return 0.0;
    }
    value_noise(x, z, seed)
}

/// Deterministic 2D fractal Brownian motion (FBM) value noise.
#[no_mangle]
pub extern "C" fn irige_noise_fbm_2d(x: f32, z: f32, seed: u32, octaves: u32) -> f32 {
    if !x.is_finite() || !z.is_finite() {
        return 0.0;
    }
    fbm_noise(x, z, seed, octaves)
}

/// Deterministic 2D ridged multifractal FBM noise for alpine ridges and peaks.
#[no_mangle]
pub extern "C" fn irige_noise_ridged_fbm_2d(x: f32, z: f32, seed: u32, octaves: u32) -> f32 {
    if !x.is_finite() || !z.is_finite() {
        return 0.0;
    }
    ridged_fbm_noise(x, z, seed, octaves)
}

#[inline]
pub(crate) fn sanitize_terrain_args(
    world_size: f32,
    max_height: f32,
    seed: u32,
    octaves: u32,
) -> (f32, f32, u32, u32) {
    let ws = if world_size.is_finite() && world_size > 1.0 {
        world_size.clamp(16.0, 4096.0)
    } else {
        DEFAULT_WORLD_SIZE
    };
    let mh = if max_height.is_finite() && max_height > 0.0 {
        max_height.clamp(1.0, 500.0)
    } else {
        DEFAULT_MAX_HEIGHT
    };
    let oct = if octaves > 0 { octaves.min(16) } else { DEFAULT_OCTAVES };
    (ws, mh, seed, oct)
}

#[inline]
pub(crate) fn sample_terrain_height_core(
    x: f32,
    z: f32,
    world_size: f32,
    max_height: f32,
    seed: u32,
    octaves: u32,
) -> f32 {
    if !x.is_finite() || !z.is_finite() {
        return 0.0;
    }

    let nx = x * 0.0085;
    let nz = z * 0.0085;

    let base = fbm_noise(nx, nz, seed, octaves);
    let ridges =
        ridged_fbm_noise(nx * 1.45, nz * 1.45, seed.wrapping_add(503), octaves.saturating_add(1));

    let mut combined = base * 0.55 + ridges * 0.65;
    let terrace_steps = 5.0f32;
    let scaled = combined * terrace_steps;
    let floored = scaled.floor();
    let terraced = (floored + smoothstep(scaled - floored)) / terrace_steps;
    combined = combined * 0.68 + terraced * 0.32;

    let valley_dist = (x * x * 0.25 + z * z * 0.08).sqrt() / (world_size * 0.42);
    let valley_mask = valley_dist.clamp(0.28, 1.0);

    combined * valley_mask * max_height
}

/// Evaluates deterministic procedural alpine/highland terrain elevation at world `(x, z)`.
///
/// # Safety
/// If `params` is non-null, it must point to a valid, properly aligned `IrigeTerrainParams`.
#[no_mangle]
pub unsafe extern "C" fn irige_terrain_sample_height(
    x: f32,
    z: f32,
    params: *const IrigeTerrainParams,
) -> f32 {
    let (world_size, max_height, seed, octaves) = if params.is_null() {
        (DEFAULT_WORLD_SIZE, DEFAULT_MAX_HEIGHT, DEFAULT_SEED, DEFAULT_OCTAVES)
    } else {
        // SAFETY: Caller guarantees `params` points to a readable `IrigeTerrainParams` when non-null.
        let p = unsafe { &*params };
        sanitize_terrain_args(p.world_size, p.max_height, p.seed, p.octaves)
    };

    sample_terrain_height_core(x, z, world_size, max_height, seed, octaves)
}

/// Updates smoothed frame-time and FPS telemetry in place using an exponential moving average.
///
/// # Safety
/// If `probe` is non-null, it must be uniquely accessible and properly aligned.
#[no_mangle]
pub unsafe extern "C" fn irige_telemetry_update(probe: *mut IrigeTelemetryProbe, frame_seconds: f64) {
    if probe.is_null() {
        return;
    }

    // SAFETY: Caller guarantees exclusive mutable access to a valid `IrigeTelemetryProbe`.
    let state = unsafe { &mut *probe };
    let dt = if frame_seconds.is_finite() && frame_seconds >= 0.0 {
        frame_seconds
    } else {
        0.0
    };
    let raw_ms = dt * 1000.0;
    state.raw_frame_ms = raw_ms;

    const ALPHA: f64 = 0.08;
    if state.smoothed_frame_ms <= 0.0 {
        state.smoothed_frame_ms = raw_ms;
    } else {
        state.smoothed_frame_ms = state.smoothed_frame_ms * (1.0 - ALPHA) + raw_ms * ALPHA;
    }

    state.smoothed_fps = if state.smoothed_frame_ms > 0.0001 {
        1000.0 / state.smoothed_frame_ms
    } else {
        0.0
    };
    state.frame_index = state.frame_index.wrapping_add(1);
}

#[cfg(test)]
mod tests {
    use super::*;
    use core::ffi::CStr;

    #[test]
    fn probe_exposes_valid_c_strings_and_abi() {
        let probe = irige_core_probe();
        assert_eq!(probe.version.abi_version, C_ABI_VERSION);
        assert_eq!(probe.version.major, 0);
        assert_eq!(probe.version.minor, 1);
        assert!(!probe.engine_name.is_null());
        assert!(!probe.core_backend.is_null());

        let name = unsafe { CStr::from_ptr(probe.engine_name) }.to_str().unwrap();
        let backend = unsafe { CStr::from_ptr(probe.core_backend) }.to_str().unwrap();
        assert_eq!(name, "Irige Game Engine");
        assert!(backend.contains("irige_core"));
    }

    #[test]
    fn hashes_and_noise_are_deterministic_and_bounded() {
        assert_eq!(irige_hash_u64(42), irige_hash_u64(42));
        assert_ne!(irige_hash_u64(42), irige_hash_u64(43));

        for z in -10..10 {
            for x in -10..10 {
                let h = irige_hash_2d(x, z, DEFAULT_SEED);
                assert!((0.0..1.0).contains(&h));

                let n = irige_noise_value_2d(x as f32 * 0.37, z as f32 * 0.51, DEFAULT_SEED);
                assert!((0.0..=1.0).contains(&n));
            }
        }
    }

    #[test]
    fn terrain_height_is_deterministic_and_handles_null_params() {
        let params = IrigeTerrainParams {
            world_size: 360.0,
            max_height: 48.0,
            seed: DEFAULT_SEED,
            octaves: 4,
        };
        let h1 = unsafe { irige_terrain_sample_height(12.5, -44.25, &params) };
        let h2 = unsafe { irige_terrain_sample_height(12.5, -44.25, core::ptr::null()) };
        assert!(h1.is_finite());
        assert!((h1 - h2).abs() < 1e-6);

        let nan_h = unsafe { irige_terrain_sample_height(f32::NAN, 0.0, &params) };
        assert_eq!(nan_h, 0.0);
    }

    #[test]
    fn telemetry_update_handles_null_and_smooths_fps() {
        unsafe {
            irige_telemetry_update(core::ptr::null_mut(), 0.016);
        }

        let mut telemetry = IrigeTelemetryProbe::default();
        unsafe {
            irige_telemetry_update(&mut telemetry, 1.0 / 60.0);
            irige_telemetry_update(&mut telemetry, 1.0 / 60.0);
            irige_telemetry_update(&mut telemetry, f64::NAN);
        }
        assert_eq!(telemetry.frame_index, 3);
        assert!(telemetry.smoothed_frame_ms.is_finite());
        assert!(telemetry.smoothed_fps.is_finite());
    }
}
