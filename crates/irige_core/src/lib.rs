//! Memory-safe, race-free core systems for Irige Game Engine.
//!
//! All public symbols in this crate conform to the stable C11 ABI defined in
//! `include/irige/c_api.h`.

use core::ffi::c_char;

mod heightmap;
mod physics;
mod pool;
pub use physics::*;
use heightmap::IrigeHeightmap;
use pool::{WorkerPool, CACHE_LINE_ENTITIES};

/// Stable ABI revision matching `IRIGE_C_ABI_VERSION` in `include/irige/c_api.h`.
pub const C_ABI_VERSION: u32 = 1;

/// Fixed upper bound on entities per `IrigeEcsWorld` (`IRIGE_ECS_MAX_ENTITIES`).
pub const IRIGE_ECS_MAX_ENTITIES: u32 = 16_384;

/// Number of procedural mesh buckets in the Stage 3 megabuffer (`IRIGE_ECS_MESH_COUNT`).
pub const IRIGE_ECS_MESH_COUNT: u32 = 3;

const MAX_ENTITIES: usize = IRIGE_ECS_MAX_ENTITIES as usize;
const MAX_BUCKETS: usize = 16;
const ENTITY_FLAG_ACTIVE: u32 = 1;

const DEFAULT_WORLD_SIZE: f32 = 360.0;
const DEFAULT_MAX_HEIGHT: f32 = 48.0;
const DEFAULT_SEED: u32 = 1337;
const DEFAULT_OCTAVES: u32 = 4;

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

/// Tightly packed 80-byte GPU per-instance payload matching GLSL `std430` layout.
#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct IrigeInstanceData {
    pub model: [f32; 16],
    pub color_roughness: [f32; 4],
}

/// Contiguous per-mesh instance slice produced by `irige_ecs_cull_and_pack`.
#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct IrigeDrawBucket {
    pub base_instance: u32,
    pub instance_count: u32,
}

const _: () = assert!(core::mem::size_of::<IrigeInstanceData>() == 80);
const _: () = assert!(core::mem::size_of::<IrigeDrawBucket>() == 8);
const _: () = assert!(MAX_ENTITIES % 64 == 0);

/// Pre-allocated Structure-of-Arrays (SoA) ECS world with zero per-frame heap allocations.
pub struct IrigeEcsWorld {
    capacity: usize,
    count: usize,
    terrain_octaves: u32,
    pos_x: Vec<f32>,
    pos_y: Vec<f32>,
    pos_z: Vec<f32>,
    vel_x: Vec<f32>,
    vel_z: Vec<f32>,
    yaw: Vec<f32>,
    scale: Vec<f32>,
    color_r: Vec<f32>,
    color_g: Vec<f32>,
    color_b: Vec<f32>,
    roughness: Vec<f32>,
    mesh_id: Vec<u32>,
    flags: Vec<u32>,
    heightmap: IrigeHeightmap,
    pool: Option<WorkerPool>,
}

impl IrigeEcsWorld {
    fn with_capacity(capacity: usize) -> Self {
        let cap = capacity.clamp(1, MAX_ENTITIES);
        Self {
            capacity: cap,
            count: 0,
            terrain_octaves: DEFAULT_OCTAVES,
            pos_x: Vec::with_capacity(cap),
            pos_y: Vec::with_capacity(cap),
            pos_z: Vec::with_capacity(cap),
            vel_x: Vec::with_capacity(cap),
            vel_z: Vec::with_capacity(cap),
            yaw: Vec::with_capacity(cap),
            scale: Vec::with_capacity(cap),
            color_r: Vec::with_capacity(cap),
            color_g: Vec::with_capacity(cap),
            color_b: Vec::with_capacity(cap),
            roughness: Vec::with_capacity(cap),
            mesh_id: Vec::with_capacity(cap),
            flags: Vec::with_capacity(cap),
            heightmap: IrigeHeightmap::new(),
            pool: None,
        }
    }

    fn ensure_pool(&mut self) {
        if self.pool.is_none() {
            self.pool = Some(WorkerPool::new());
        }
    }

    fn clear(&mut self) {
        self.count = 0;
        self.pos_x.clear();
        self.pos_y.clear();
        self.pos_z.clear();
        self.vel_x.clear();
        self.vel_z.clear();
        self.yaw.clear();
        self.scale.clear();
        self.color_r.clear();
        self.color_g.clear();
        self.color_b.clear();
        self.roughness.clear();
        self.mesh_id.clear();
        self.flags.clear();
    }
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

    // Base rolling highland plateau + dramatic alpine ridged escarpments
    let base = fbm_noise(nx, nz, seed, octaves);
    let ridges = ridged_fbm_noise(nx * 1.45, nz * 1.45, seed.wrapping_add(503), octaves.saturating_add(1));

    // Soft mesa terracing for flat-topped highland plateaus
    let mut combined = base * 0.55 + ridges * 0.65;
    let terrace_steps = 5.0f32;
    let scaled = combined * terrace_steps;
    let floored = scaled.floor();
    let terraced = (floored + smoothstep(scaled - floored)) / terrace_steps;
    combined = combined * 0.68 + terraced * 0.32;

    // Carve a central canyon / valley near origin for clear sightlines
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
pub unsafe extern "C" fn irige_telemetry_update(
    probe: *mut IrigeTelemetryProbe,
    frame_seconds: f64,
) {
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

#[inline]
fn hash_to_unit_f32(hash: u64) -> f32 {
    ((hash >> 40) as u32) as f32 / (16_777_216.0f32)
}

/// Allocates a fixed-capacity Rust SoA ECS world once (`0` -> `IRIGE_ECS_MAX_ENTITIES`).
#[no_mangle]
pub extern "C" fn irige_ecs_create(capacity: u32) -> *mut IrigeEcsWorld {
    let cap = if capacity == 0 {
        MAX_ENTITIES
    } else {
        (capacity as usize).min(MAX_ENTITIES)
    };
    Box::into_raw(Box::new(IrigeEcsWorld::with_capacity(cap)))
}

/// Frees a Rust SoA ECS world created by `irige_ecs_create`. Safe no-op on null.
///
/// # Safety
/// `world` must be either null or a valid pointer previously returned by `irige_ecs_create`
/// that has not already been destroyed.
#[no_mangle]
pub unsafe extern "C" fn irige_ecs_destroy(world: *mut IrigeEcsWorld) {
    if !world.is_null() {
        // SAFETY: Caller transfers ownership back to Rust for destruction once.
        unsafe { drop(Box::from_raw(world)) };
    }
}

/// Clears all entities in `world` without freeing pre-allocated SoA buffers.
///
/// # Safety
/// If `world` is non-null, it must be uniquely accessible and properly aligned.
#[no_mangle]
pub unsafe extern "C" fn irige_ecs_clear(world: *mut IrigeEcsWorld) {
    if let Some(w) = unsafe { world.as_mut() } {
        w.clear();
    }
}

/// Copies all active entities from `src` into pre-allocated `dst` with zero heap allocations.
///
/// # Safety
/// Non-null pointers must point to distinct, valid `IrigeEcsWorld` instances.
#[no_mangle]
pub unsafe extern "C" fn irige_ecs_copy(dst: *mut IrigeEcsWorld, src: *const IrigeEcsWorld) {
    if dst.is_null() || src.is_null() || core::ptr::eq(dst, src) {
        return;
    }
    let dst_w = unsafe { &mut *dst };
    let src_w = unsafe { &*src };
    dst_w.clear();

    let n = src_w.count.min(dst_w.capacity);
    dst_w.count = n;
    dst_w.terrain_octaves = src_w.terrain_octaves;
    dst_w.pos_x.extend_from_slice(&src_w.pos_x[..n]);
    dst_w.pos_y.extend_from_slice(&src_w.pos_y[..n]);
    dst_w.pos_z.extend_from_slice(&src_w.pos_z[..n]);
    dst_w.vel_x.extend_from_slice(&src_w.vel_x[..n]);
    dst_w.vel_z.extend_from_slice(&src_w.vel_z[..n]);
    dst_w.yaw.extend_from_slice(&src_w.yaw[..n]);
    dst_w.scale.extend_from_slice(&src_w.scale[..n]);
    dst_w.color_r.extend_from_slice(&src_w.color_r[..n]);
    dst_w.color_g.extend_from_slice(&src_w.color_g[..n]);
    dst_w.color_b.extend_from_slice(&src_w.color_b[..n]);
    dst_w.roughness.extend_from_slice(&src_w.roughness[..n]);
    dst_w.mesh_id.extend_from_slice(&src_w.mesh_id[..n]);
    dst_w.flags.extend_from_slice(&src_w.flags[..n]);
    dst_w.heightmap.copy_from(&src_w.heightmap);
}

/// Returns the active entity count in `world` (`0` if null).
///
/// # Safety
/// If `world` is non-null, it must point to a valid `IrigeEcsWorld`.
#[no_mangle]
pub unsafe extern "C" fn irige_ecs_count(world: *const IrigeEcsWorld) -> u32 {
    unsafe { world.as_ref() }.map_or(0, |w| w.count as u32)
}

/// Returns the pre-allocated capacity of `world` (`0` if null).
///
/// # Safety
/// If `world` is non-null, it must point to a valid `IrigeEcsWorld`.
#[no_mangle]
pub unsafe extern "C" fn irige_ecs_capacity(world: *const IrigeEcsWorld) -> u32 {
    unsafe { world.as_ref() }.map_or(0, |w| w.capacity as u32)
}

/// Deterministically clears and spawns up to `target_count` entities across terrain bounds
/// with varied mesh IDs, scale, PBR tints, and horizontal velocities.
///
/// # Safety
/// If `world` is non-null, it must be uniquely accessible and properly aligned.
#[no_mangle]
pub unsafe extern "C" fn irige_ecs_spawn_grid(
    world: *mut IrigeEcsWorld,
    target_count: u32,
    terrain_world_size: f32,
    terrain_max_height: f32,
    terrain_seed: u32,
    terrain_octaves: u32,
    spawn_seed: u32,
) -> u32 {
    let Some(w) = (unsafe { world.as_mut() }) else {
        return 0;
    };

    w.clear();
    let (ws, mh, tseed, oct) =
        sanitize_terrain_args(terrain_world_size, terrain_max_height, terrain_seed, terrain_octaves);
    w.terrain_octaves = oct;

    let count = (target_count as usize).min(w.capacity);
    if count >= 512 {
        w.ensure_pool();
    }
    w.heightmap.sync(ws, mh, tseed, oct, w.pool.as_ref());

    if count == 0 {
        return 0;
    }

    const PALETTE: [[f32; 3]; 6] = [
        [0.24, 0.51, 0.72], // Slate blue
        [0.74, 0.45, 0.24], // Warm terracotta
        [0.30, 0.56, 0.34], // Alpine sage
        [0.72, 0.62, 0.36], // Ochre sandstone
        [0.58, 0.36, 0.26], // Weathered bronze
        [0.68, 0.71, 0.75], // Pale limestone
    ];

    let cols = ((count as f32).sqrt().ceil() as usize).max(1);
    let rows = count.div_ceil(cols).max(1);
    let half_spawn = ws * 0.44;
    let cell_x = (half_spawn * 2.0) / (cols as f32);
    let cell_z = (half_spawn * 2.0) / (rows as f32);

    let seed_mix = (u64::from(spawn_seed) << 32) ^ u64::from(tseed);

    for i in 0..count {
        let col = i % cols;
        let row = i / cols;

        let h0 = irige_hash_u64((i as u64).wrapping_mul(0x9E37_79B9_7F4A_7C15) ^ seed_mix);
        let h1 = irige_hash_u64(h0 ^ 0xA076_1D64_78BD_642F);
        let h2 = irige_hash_u64(h1 ^ 0xE703_7ED1_A0B4_28DB);

        let jx = (hash_to_unit_f32(h0) - 0.5) * 0.76 * cell_x;
        let jz = (hash_to_unit_f32(h1) - 0.5) * 0.76 * cell_z;

        let px = (-half_spawn + (col as f32 + 0.5) * cell_x + jx).clamp(-half_spawn, half_spawn);
        let pz = (-half_spawn + (row as f32 + 0.5) * cell_z + jz).clamp(-half_spawn, half_spawn);
        let py = w.heightmap.sample_height(px, pz);

        let angle = hash_to_unit_f32(h2) * core::f32::consts::TAU;
        let speed = 2.8 + hash_to_unit_f32(h0.rotate_left(17)) * 6.4;
        let (sn, cs) = angle.sin_cos();
        let vx = sn * speed;
        let vz = cs * speed;

        let sc = 0.70 + hash_to_unit_f32(h1.rotate_left(23)) * 0.85;
        let mesh = ((h2 >> 12) as u32) % IRIGE_ECS_MESH_COUNT;

        let pal = PALETTE[((h2 >> 20) as usize) % PALETTE.len()];
        let tint_var = 0.88 + hash_to_unit_f32(h0.rotate_left(37)) * 0.24;
        let rough = 0.24 + hash_to_unit_f32(h1.rotate_left(41)) * 0.62;

        w.pos_x.push(px);
        w.pos_y.push(py);
        w.pos_z.push(pz);
        w.vel_x.push(vx);
        w.vel_z.push(vz);
        w.yaw.push(vx.atan2(vz));
        w.scale.push(sc);
        w.color_r.push((pal[0] * tint_var).clamp(0.03, 0.96));
        w.color_g.push((pal[1] * tint_var).clamp(0.03, 0.96));
        w.color_b.push((pal[2] * tint_var).clamp(0.03, 0.96));
        w.roughness.push(rough);
        w.mesh_id.push(mesh);
        w.flags.push(ENTITY_FLAG_ACTIVE);
    }

    w.count = count;
    count as u32
}

struct PtrMutF32(*mut f32);
unsafe impl Send for PtrMutF32 {}
unsafe impl Sync for PtrMutF32 {}

struct EcsStepCtx<'a> {
    pos_x: PtrMutF32,
    pos_y: PtrMutF32,
    pos_z: PtrMutF32,
    vel_x: PtrMutF32,
    vel_z: PtrMutF32,
    yaw: PtrMutF32,
    flags: &'a [u32],
    heightmap: &'a IrigeHeightmap,
    step_dt: f32,
    bound: f32,
}

fn step_ecs_chunk(ctx: &EcsStepCtx<'_>, start: usize, end: usize) {
    let chunk_len = end - start;
    // SAFETY: Caller / `WorkerPool` guarantees `[start, end)` ranges are strictly disjoint across
    // all worker threads and strictly within `world.count <= capacity`.
    let (px_s, py_s, pz_s, vx_s, vz_s, yaw_s) = unsafe {
        (
            core::slice::from_raw_parts_mut(ctx.pos_x.0.add(start), chunk_len),
            core::slice::from_raw_parts_mut(ctx.pos_y.0.add(start), chunk_len),
            core::slice::from_raw_parts_mut(ctx.pos_z.0.add(start), chunk_len),
            core::slice::from_raw_parts_mut(ctx.vel_x.0.add(start), chunk_len),
            core::slice::from_raw_parts_mut(ctx.vel_z.0.add(start), chunk_len),
            core::slice::from_raw_parts_mut(ctx.yaw.0.add(start), chunk_len),
        )
    };
    let flags_s = &ctx.flags[start..end];
    let step_dt = ctx.step_dt;
    let bound = ctx.bound;

    for i in 0..chunk_len {
        if (flags_s[i] & ENTITY_FLAG_ACTIVE) == 0 {
            continue;
        }
        let mut px = px_s[i];
        let mut pz = pz_s[i];

        if step_dt > 0.0 {
            let mut vx = vx_s[i];
            let mut vz = vz_s[i];
            let mut bounced = false;

            px += vx * step_dt;
            pz += vz * step_dt;

            if px > bound {
                px = bound;
                vx = -vx.abs();
                bounced = true;
            } else if px < -bound {
                px = -bound;
                vx = vx.abs();
                bounced = true;
            }

            if pz > bound {
                pz = bound;
                vz = -vz.abs();
                bounced = true;
            } else if pz < -bound {
                pz = -bound;
                vz = vz.abs();
                bounced = true;
            }

            px_s[i] = px;
            pz_s[i] = pz;
            if bounced {
                vx_s[i] = vx;
                vz_s[i] = vz;
                yaw_s[i] = vx.atan2(vz);
            }
        }

        py_s[i] = ctx.heightmap.sample_height(px, pz);
    }
}

/// Rebuilds/synchronizes the pre-baked `256x256` L2-cached heightmap inside `world`
/// only when terrain parameters changed. Performs zero heap allocations.
///
/// # Safety
/// If `world` is non-null, it must be uniquely accessible and properly aligned.
#[no_mangle]
pub unsafe extern "C" fn irige_ecs_sync_heightmap(
    world: *mut IrigeEcsWorld,
    terrain_world_size: f32,
    terrain_max_height: f32,
    terrain_seed: u32,
    terrain_octaves: u32,
) {
    let Some(w) = (unsafe { world.as_mut() }) else {
        return;
    };
    let (ws, mh, tseed, oct) = sanitize_terrain_args(
        terrain_world_size,
        terrain_max_height,
        terrain_seed,
        terrain_octaves,
    );
    w.terrain_octaves = oct;
    if w.capacity >= 512 {
        w.ensure_pool();
    }
    w.heightmap.sync(ws, mh, tseed, oct, w.pool.as_ref());
}

/// Steps all active entities in `world` across parallel CPU chunks, applies boundary steering,
/// and grounds `pos_y` using O(1) L2-cached bilinear heightmap lookup with zero heap allocations.
///
/// # Safety
/// If `world` is non-null, it must be uniquely accessible and properly aligned.
#[no_mangle]
pub unsafe extern "C" fn irige_ecs_step(
    world: *mut IrigeEcsWorld,
    dt: f32,
    half_extent: f32,
    sim_speed: f32,
    terrain_world_size: f32,
    terrain_max_height: f32,
    terrain_seed: u32,
) {
    let Some(w) = (unsafe { world.as_mut() }) else {
        return;
    };
    if w.count == 0 {
        return;
    }

    let safe_dt = if dt.is_finite() && dt > 0.0 { dt.min(0.1) } else { 0.0 };
    let safe_speed = if sim_speed.is_finite() && sim_speed >= 0.0 {
        sim_speed.min(10.0)
    } else {
        0.0
    };
    let step_dt = safe_dt * safe_speed;

    let (ws, mh, tseed, oct) = sanitize_terrain_args(
        terrain_world_size,
        terrain_max_height,
        terrain_seed,
        w.terrain_octaves,
    );
    let bound = if half_extent.is_finite() && half_extent > 4.0 {
        half_extent.min(ws * 0.48)
    } else {
        ws * 0.45
    };

    let n = w.count;
    if n >= 512 {
        w.ensure_pool();
    }
    w.heightmap.sync(ws, mh, tseed, oct, w.pool.as_ref());

    let ctx = EcsStepCtx {
        pos_x: PtrMutF32(w.pos_x.as_mut_ptr()),
        pos_y: PtrMutF32(w.pos_y.as_mut_ptr()),
        pos_z: PtrMutF32(w.pos_z.as_mut_ptr()),
        vel_x: PtrMutF32(w.vel_x.as_mut_ptr()),
        vel_z: PtrMutF32(w.vel_z.as_mut_ptr()),
        yaw: PtrMutF32(w.yaw.as_mut_ptr()),
        flags: &w.flags[..n],
        heightmap: &w.heightmap,
        step_dt,
        bound,
    };

    if let Some(pool) = w.pool.as_ref() {
        pool.parallel_for_aligned(n, CACHE_LINE_ENTITIES, 512, &ctx, step_ecs_chunk);
    } else {
        step_ecs_chunk(&ctx, 0, n);
    }
}

/// Runs 6-plane sphere frustum culling, groups visible entities by `mesh_id` into contiguous
/// slices inside `out_instances`, and fills `out_buckets` with zero heap allocations.
///
/// # Safety
/// - If `world` is non-null, it must point to a valid `IrigeEcsWorld`.
/// - When `enable_culling != 0`, `frustum_planes` must point to 24 readable `f32` values
///   (6 normalized inward-facing planes `[nx, ny, nz, d]`).
/// - `out_buckets` must point to `bucket_count` writable `IrigeDrawBucket` entries.
/// - `out_instances` must point to `out_capacity` writable `IrigeInstanceData` entries.
#[no_mangle]
pub unsafe extern "C" fn irige_ecs_cull_and_pack(
    world: *const IrigeEcsWorld,
    frustum_planes: *const f32,
    enable_culling: u8,
    out_instances: *mut IrigeInstanceData,
    out_capacity: u32,
    out_buckets: *mut IrigeDrawBucket,
    bucket_count: u32,
) -> u32 {
    if !out_buckets.is_null() && bucket_count > 0 {
        for b in 0..bucket_count as usize {
            // SAFETY: Caller guarantees `out_buckets` has `bucket_count` writable entries.
            unsafe {
                *out_buckets.add(b) = IrigeDrawBucket::default();
            }
        }
    }

    let Some(w) = (unsafe { world.as_ref() }) else {
        return 0;
    };
    if w.count == 0 || out_buckets.is_null() || bucket_count == 0 || out_instances.is_null() || out_capacity == 0 {
        return 0;
    }

    let buckets = (bucket_count as usize).min(MAX_BUCKETS);
    let len = w.count.min(MAX_ENTITIES);

    let mut planes = [[0.0f32; 4]; 6];
    let mut do_cull = enable_culling != 0 && !frustum_planes.is_null();
    if do_cull {
        // SAFETY: Caller guarantees `frustum_planes` points to 24 readable floats.
        let raw = unsafe { core::slice::from_raw_parts(frustum_planes, 24) };
        for (p_idx, plane) in planes.iter_mut().enumerate() {
            let base = p_idx * 4;
            plane[0] = raw[base];
            plane[1] = raw[base + 1];
            plane[2] = raw[base + 2];
            plane[3] = raw[base + 3];
            if !plane[0].is_finite() || !plane[1].is_finite() || !plane[2].is_finite() || !plane[3].is_finite() {
                do_cull = false;
                break;
            }
        }
    }

    // Pass 1: Frustum test once per entity, record visibility bitset on stack, count per-mesh totals
    let mut vis_bits = [0u64; MAX_ENTITIES / 64];
    let mut counts = [0u32; MAX_BUCKETS];

    for i in 0..len {
        if (w.flags[i] & ENTITY_FLAG_ACTIVE) == 0 {
            continue;
        }
        let mesh = w.mesh_id[i] as usize;
        if mesh >= buckets {
            continue;
        }

        if do_cull {
            let sc = w.scale[i];
            let cx = w.pos_x[i];
            let cy = w.pos_y[i] + sc * 1.1;
            let cz = w.pos_z[i];
            let radius = sc * 1.65;

            let mut visible = true;
            for p in &planes {
                let dist = p[0] * cx + p[1] * cy + p[2] * cz + p[3];
                if dist < -radius {
                    visible = false;
                    break;
                }
            }
            if !visible {
                continue;
            }
        }

        vis_bits[i >> 6] |= 1u64 << (i & 63);
        counts[mesh] += 1;
    }

    // Prefix sum bucket ranges bounded by `out_capacity`
    let mut total_packed = 0u32;
    let mut write_cursors = [0u32; MAX_BUCKETS];
    let mut write_limits = [0u32; MAX_BUCKETS];

    for b in 0..buckets {
        let avail = out_capacity.saturating_sub(total_packed);
        let take = counts[b].min(avail);
        // SAFETY: `b < buckets <= bucket_count` and `out_buckets` is non-null.
        unsafe {
            *out_buckets.add(b) = IrigeDrawBucket {
                base_instance: total_packed,
                instance_count: take,
            };
        }
        write_cursors[b] = total_packed;
        write_limits[b] = total_packed + take;
        total_packed += take;
    }

    if total_packed == 0 {
        return 0;
    }

    // Pass 2: Build 80-byte GPU instance payloads strictly for visible entities
    let word_count = len.div_ceil(64);
    for (w_idx, &word_val) in vis_bits.iter().enumerate().take(word_count) {
        let mut word = word_val;
        while word != 0 {
            let bit = word.trailing_zeros() as usize;
            word &= word - 1;
            let i = (w_idx << 6) | bit;
            let b = w.mesh_id[i] as usize;
            let dst_idx = write_cursors[b];
            if dst_idx < write_limits[b] {
                write_cursors[b] = dst_idx + 1;
                let s = w.scale[i];
                let (sn, c) = w.yaw[i].sin_cos();
                let payload = IrigeInstanceData {
                    model: [
                        s * c,  0.0, -s * sn, 0.0,
                        0.0,    s,    0.0,    0.0,
                        s * sn, 0.0,  s * c,  0.0,
                        w.pos_x[i], w.pos_y[i], w.pos_z[i], 1.0,
                    ],
                    color_roughness: [
                        w.color_r[i],
                        w.color_g[i],
                        w.color_b[i],
                        w.roughness[i],
                    ],
                };
                // SAFETY: `dst_idx < write_limits[b] <= total_packed <= out_capacity`.
                unsafe {
                    *out_instances.add(dst_idx as usize) = payload;
                }
            }
        }
    }

    total_packed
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

    #[test]
    fn ecs_spawn_clear_copy_and_capacity_invariants() {
        let world = irige_ecs_create(0);
        assert!(!world.is_null());
        unsafe {
            assert_eq!(irige_ecs_capacity(world), IRIGE_ECS_MAX_ENTITIES);
            assert_eq!(irige_ecs_count(world), 0);

            let spawned = irige_ecs_spawn_grid(world, 10_000, 360.0, 48.0, DEFAULT_SEED, 4, 2026);
            assert_eq!(spawned, 10_000);
            assert_eq!(irige_ecs_count(world), 10_000);

            // Capacity must stay strictly unchanged after spawn & clear (zero reallocations)
            let wref = &*world;
            assert_eq!(wref.pos_x.capacity(), MAX_ENTITIES);
            assert_eq!(wref.mesh_id.capacity(), MAX_ENTITIES);

            let snap = irige_ecs_create(IRIGE_ECS_MAX_ENTITIES);
            irige_ecs_copy(snap, world);
            assert_eq!(irige_ecs_count(snap), 10_000);
            assert!(((&*snap).pos_x[42] - wref.pos_x[42]).abs() < 1e-6);

            irige_ecs_clear(world);
            assert_eq!(irige_ecs_count(world), 0);
            assert_eq!((&*world).pos_x.capacity(), MAX_ENTITIES);

            // Clamping past capacity
            let clamped = irige_ecs_spawn_grid(world, 99_999, 360.0, 48.0, DEFAULT_SEED, 4, 77);
            assert_eq!(clamped, IRIGE_ECS_MAX_ENTITIES);

            irige_ecs_destroy(snap);
            irige_ecs_destroy(world);
        }
    }

    #[test]
    fn ecs_step_moves_steers_and_grounds_entities() {
        let w1 = irige_ecs_create(256);
        let w2 = irige_ecs_create(256);
        unsafe {
            irige_ecs_spawn_grid(w1, 128, 360.0, 48.0, DEFAULT_SEED, 4, 99);
            irige_ecs_spawn_grid(w2, 128, 360.0, 48.0, DEFAULT_SEED, 4, 99);

            let x0 = (&*w1).pos_x[0];
            let z0 = (&*w1).pos_z[0];

            for _ in 0..30 {
                irige_ecs_step(w1, 1.0 / 60.0, 150.0, 1.5, 360.0, 48.0, DEFAULT_SEED);
                irige_ecs_step(w2, 1.0 / 60.0, 150.0, 1.5, 360.0, 48.0, DEFAULT_SEED);
            }

            let r1 = &*w1;
            let r2 = &*w2;
            assert!((r1.pos_x[0] - x0).abs() > 1e-3 || (r1.pos_z[0] - z0).abs() > 1e-3);
            assert!((r1.pos_x[0] - r2.pos_x[0]).abs() < 1e-6);
            assert!((r1.pos_y[0] - r2.pos_y[0]).abs() < 1e-6);

            let params = IrigeTerrainParams {
                world_size: 360.0,
                max_height: 48.0,
                seed: DEFAULT_SEED,
                octaves: 4,
            };
            for i in 0..r1.count {
                assert!(r1.pos_x[i].abs() <= 150.0 + 1e-4);
                assert!(r1.pos_z[i].abs() <= 150.0 + 1e-4);
                let cached_y = r1.heightmap.sample_height(r1.pos_x[i], r1.pos_z[i]);
                assert!((r1.pos_y[i] - cached_y).abs() < 1e-5);
                let expected_y = irige_terrain_sample_height(r1.pos_x[i], r1.pos_z[i], &params);
                assert!((r1.pos_y[i] - expected_y).abs() < 0.75);
            }

            irige_ecs_destroy(w1);
            irige_ecs_destroy(w2);
        }
    }

    #[test]
    fn ecs_parallel_step_matches_sequential_deterministically_for_10k_entities() {
        let w_par = irige_ecs_create(IRIGE_ECS_MAX_ENTITIES);
        let w_seq = irige_ecs_create(IRIGE_ECS_MAX_ENTITIES);
        unsafe {
            let count = irige_ecs_spawn_grid(w_par, 10_000, 360.0, 48.0, DEFAULT_SEED, 4, 2026);
            assert_eq!(count, 10_000);
            irige_ecs_copy(w_seq, w_par);
            // Force `w_seq` onto the single-threaded path to verify parallel bit-exact determinism
            (&mut *w_seq).pool = None;

            for _ in 0..16 {
                irige_ecs_step(w_par, 1.0 / 60.0, 150.0, 1.25, 360.0, 48.0, DEFAULT_SEED);
                // Keep `w_seq.pool = None` before stepping if len >= 512 would auto-create it:
                // step directly with sequential helper after heightmap sync
                let ws = &mut *w_seq;
                ws.heightmap.sync(360.0, 48.0, DEFAULT_SEED, ws.terrain_octaves, None);
                let seq_ctx = EcsStepCtx {
                    pos_x: PtrMutF32(ws.pos_x.as_mut_ptr()),
                    pos_y: PtrMutF32(ws.pos_y.as_mut_ptr()),
                    pos_z: PtrMutF32(ws.pos_z.as_mut_ptr()),
                    vel_x: PtrMutF32(ws.vel_x.as_mut_ptr()),
                    vel_z: PtrMutF32(ws.vel_z.as_mut_ptr()),
                    yaw: PtrMutF32(ws.yaw.as_mut_ptr()),
                    flags: &ws.flags[..ws.count],
                    heightmap: &ws.heightmap,
                    step_dt: (1.0 / 60.0) * 1.25,
                    bound: 150.0,
                };
                step_ecs_chunk(&seq_ctx, 0, ws.count);
            }

            let rp = &*w_par;
            let rs = &*w_seq;
            for i in 0..rp.count {
                assert_eq!(rp.pos_x[i].to_bits(), rs.pos_x[i].to_bits());
                assert_eq!(rp.pos_y[i].to_bits(), rs.pos_y[i].to_bits());
                assert_eq!(rp.pos_z[i].to_bits(), rs.pos_z[i].to_bits());
                assert_eq!(rp.vel_x[i].to_bits(), rs.vel_x[i].to_bits());
                assert_eq!(rp.vel_z[i].to_bits(), rs.vel_z[i].to_bits());
                assert_eq!(rp.yaw[i].to_bits(), rs.yaw[i].to_bits());
            }

            irige_ecs_destroy(w_par);
            irige_ecs_destroy(w_seq);
        }
    }

    #[test]
    fn ecs_10k_cached_parallel_step_achieves_major_speedup_over_analytic_noise() {
        let world = irige_ecs_create(IRIGE_ECS_MAX_ENTITIES);
        unsafe {
            assert_eq!(
                irige_ecs_spawn_grid(world, 10_000, 360.0, 48.0, DEFAULT_SEED, 4, 2026),
                10_000
            );
            irige_ecs_sync_heightmap(world, 360.0, 48.0, DEFAULT_SEED, 4);
            // Warm up thread pool once
            irige_ecs_step(world, 1.0 / 60.0, 150.0, 1.0, 360.0, 48.0, DEFAULT_SEED);

            const BURSTS: usize = 5;
            const STEPS_PER_BURST: usize = 10;

            let mut best_cached = std::time::Duration::MAX;
            for _ in 0..BURSTS {
                let t0 = std::time::Instant::now();
                for _ in 0..STEPS_PER_BURST {
                    irige_ecs_step(world, 1.0 / 60.0, 150.0, 1.0, 360.0, 48.0, DEFAULT_SEED);
                }
                best_cached = best_cached.min(t0.elapsed());
            }

            let wref = &*world;
            let mut sink = 0.0f32;
            let mut best_analytic = std::time::Duration::MAX;
            for _ in 0..BURSTS {
                let t1 = std::time::Instant::now();
                for _ in 0..STEPS_PER_BURST {
                    for i in 0..wref.count {
                        sink += sample_terrain_height_core(
                            wref.pos_x[i],
                            wref.pos_z[i],
                            360.0,
                            48.0,
                            DEFAULT_SEED,
                            4,
                        );
                    }
                }
                best_analytic = best_analytic.min(t1.elapsed());
            }
            assert!(sink.is_finite());

            assert!(
                best_cached * 4 < best_analytic,
                "expected >=4x speedup from L2-cached heightmap + worker pool (cached={best_cached:?}, analytic={best_analytic:?})"
            );

            irige_ecs_destroy(world);
        }
    }

    #[test]
    fn ecs_sync_heightmap_handles_null_and_updates_when_seed_changes() {
        unsafe {
            irige_ecs_sync_heightmap(core::ptr::null_mut(), 360.0, 48.0, DEFAULT_SEED, 4);
            let world = irige_ecs_create(64);
            irige_ecs_spawn_grid(world, 32, 360.0, 48.0, DEFAULT_SEED, 4, 11);
            let y_before = (&*world).pos_y[0];

            irige_ecs_sync_heightmap(world, 360.0, 48.0, DEFAULT_SEED + 77, 4);
            irige_ecs_step(world, 0.0, 150.0, 0.0, 360.0, 48.0, DEFAULT_SEED + 77);
            let y_after = (&*world).pos_y[0];
            assert!((y_after - y_before).abs() > 1e-3);

            irige_ecs_destroy(world);
        }
    }

    #[test]
    fn ecs_cull_and_pack_groups_buckets_and_culls_behind_camera() {
        let world = irige_ecs_create(64);
        unsafe {
            let w = &mut *world;
            // Entity 0: in front of camera (+Z in front plane z >= 1.0), mesh 1
            // Entity 1: behind camera (z = -50.0), mesh 0
            // Entity 2: in front of camera, mesh 0
            // Entity 3: in front of camera, mesh 2
            let ents = [
                (0.0f32, 0.0f32, 10.0f32, 1u32),
                (0.0f32, 0.0f32, -50.0f32, 0u32),
                (2.0f32, 0.0f32, 15.0f32, 0u32),
                (-3.0f32, 0.0f32, 20.0f32, 2u32),
            ];
            for (idx, &(x, y, z, mesh)) in ents.iter().enumerate() {
                w.pos_x.push(x);
                w.pos_y.push(y);
                w.pos_z.push(z);
                w.vel_x.push(0.0);
                w.vel_z.push(0.0);
                w.yaw.push(0.25 * idx as f32);
                w.scale.push(1.0);
                w.color_r.push(0.5);
                w.color_g.push(0.6);
                w.color_b.push(0.7);
                w.roughness.push(0.4);
                w.mesh_id.push(mesh);
                w.flags.push(ENTITY_FLAG_ACTIVE);
            }
            w.count = ents.len();

            // 6 inward-facing planes forming box x in [-50,50], y in [-50,50], z in [1, 100]
            let planes: [f32; 24] = [
                 1.0,  0.0,  0.0,  50.0, // Left: x >= -50
                -1.0,  0.0,  0.0,  50.0, // Right: x <= 50
                 0.0,  1.0,  0.0,  50.0, // Bottom: y >= -50
                 0.0, -1.0,  0.0,  50.0, // Top: y <= 50
                 0.0,  0.0,  1.0,  -1.0, // Near: z >= 1
                 0.0,  0.0, -1.0, 100.0, // Far: z <= 100
            ];

            let mut out = [IrigeInstanceData::default(); 64];
            let mut buckets = [IrigeDrawBucket::default(); 3];

            let vis_culled = irige_ecs_cull_and_pack(
                world,
                planes.as_ptr(),
                1,
                out.as_mut_ptr(),
                64,
                buckets.as_mut_ptr(),
                3,
            );
            assert_eq!(vis_culled, 3);
            assert_eq!(buckets[0].base_instance, 0);
            assert_eq!(buckets[0].instance_count, 1);
            assert_eq!(buckets[1].base_instance, 1);
            assert_eq!(buckets[1].instance_count, 1);
            assert_eq!(buckets[2].base_instance, 2);
            assert_eq!(buckets[2].instance_count, 1);

            // Check packed translation column [12..15] matches expected entities
            assert!((out[0].model[12] - 2.0).abs() < 1e-6);  // Entity 2 (mesh 0)
            assert!((out[1].model[12] - 0.0).abs() < 1e-6);  // Entity 0 (mesh 1)
            assert!((out[2].model[12] - (-3.0)).abs() < 1e-6); // Entity 3 (mesh 2)

            // With culling disabled, all 4 entities pack contiguously into buckets
            let vis_all = irige_ecs_cull_and_pack(
                world,
                planes.as_ptr(),
                0,
                out.as_mut_ptr(),
                64,
                buckets.as_mut_ptr(),
                3,
            );
            assert_eq!(vis_all, 4);
            assert_eq!(buckets[0].base_instance, 0);
            assert_eq!(buckets[0].instance_count, 2);
            assert_eq!(buckets[1].base_instance, 2);
            assert_eq!(buckets[1].instance_count, 1);
            assert_eq!(buckets[2].base_instance, 3);
            assert_eq!(buckets[2].instance_count, 1);

            irige_ecs_destroy(world);
        }
    }
}
