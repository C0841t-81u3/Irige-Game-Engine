//! C11 ABI boundary functions for `IrigeEcsWorld` lifecycle, stepping, and culling.

use crate::culling::{
    cull_and_pack_world, pack_raw_instances_world, IrigeDrawBucket, IrigeGpuRawInstance,
    IrigeInstanceData,
};
use crate::ecs::{IrigeEcsWorld, MAX_ENTITIES};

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
    dst_w.copy_from_world(src_w);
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
    w.spawn_grid(
        target_count,
        terrain_world_size,
        terrain_max_height,
        terrain_seed,
        terrain_octaves,
        spawn_seed,
    )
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
    w.sync_heightmap(
        terrain_world_size,
        terrain_max_height,
        terrain_seed,
        terrain_octaves,
    );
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
    w.step(
        dt,
        half_extent,
        sim_speed,
        terrain_world_size,
        terrain_max_height,
        terrain_seed,
    );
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
    unsafe {
        cull_and_pack_world(
            world,
            frustum_planes,
            enable_culling,
            out_instances,
            out_capacity,
            out_buckets,
            bucket_count,
        )
    }
}

/// Packs all active entities in `world` into compact 48-byte `IrigeGpuRawInstance` records
/// for GPU compute frustum culling & LOD compaction with zero heap allocations.
///
/// # Safety
/// - If `world` is non-null, it must point to a valid `IrigeEcsWorld`.
/// - `out_buf` must point to at least `capacity` writable `IrigeGpuRawInstance` elements.
#[no_mangle]
pub unsafe extern "C" fn irige_ecs_pack_raw_instances(
    world: *const IrigeEcsWorld,
    out_buf: *mut IrigeGpuRawInstance,
    capacity: u32,
) -> u32 {
    unsafe { pack_raw_instances_world(world, out_buf, capacity) }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{sample_terrain_height_core, DEFAULT_SEED, IRIGE_ECS_MAX_ENTITIES};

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

            let clamped = irige_ecs_spawn_grid(world, 99_999, 360.0, 48.0, DEFAULT_SEED, 4, 77);
            assert_eq!(clamped, IRIGE_ECS_MAX_ENTITIES);

            irige_ecs_destroy(snap);
            irige_ecs_destroy(world);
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
}
