//! C11 ABI exports for Spatial-Hash physics, character controller, and spring-arm raycasts.

use super::character::{raycast_spring_arm_internal, step_character_internal};
use super::collision::{cross3, dot3, mul3, norm3_or, sub3};
use super::{IrigeCharacterInput, IrigeCharacterState, IrigePhysicsWorld, ObbCollider, MAX_COLLIDERS};

/// Allocates a fixed-capacity Rust Spatial-Hash physics world (`0` -> `IRIGE_PHYSICS_MAX_COLLIDERS`).
#[no_mangle]
pub extern "C" fn irige_physics_create(capacity: u32) -> *mut IrigePhysicsWorld {
    let cap = if capacity == 0 {
        MAX_COLLIDERS
    } else {
        (capacity as usize).min(MAX_COLLIDERS)
    };
    Box::into_raw(Box::new(IrigePhysicsWorld::with_capacity(cap)))
}

/// Frees an `IrigePhysicsWorld` created by `irige_physics_create`. Safe no-op on null.
///
/// # Safety
/// `world` must be either null or a valid pointer previously returned by `irige_physics_create`.
#[no_mangle]
pub unsafe extern "C" fn irige_physics_destroy(world: *mut IrigePhysicsWorld) {
    if !world.is_null() {
        // SAFETY: Caller guarantees ownership of a live `IrigePhysicsWorld` pointer.
        drop(unsafe { Box::from_raw(world) });
    }
}

/// Clears all colliders and grid entries without freeing capacity.
///
/// # Safety
/// If non-null, `world` must point to a valid `IrigePhysicsWorld`.
#[no_mangle]
pub unsafe extern "C" fn irige_physics_clear_colliders(world: *mut IrigePhysicsWorld) {
    if let Some(w) = unsafe { world.as_mut() } {
        w.clear();
    }
}

/// Returns active static collider count in `world` (`0` if null).
///
/// # Safety
/// If non-null, `world` must point to a valid `IrigePhysicsWorld`.
#[no_mangle]
pub unsafe extern "C" fn irige_physics_collider_count(world: *const IrigePhysicsWorld) -> u32 {
    unsafe { world.as_ref() }.map_or(0, |w| w.colliders.len() as u32)
}

/// Appends a world-space OBB collider into the pre-allocated collider pool.
///
/// # Safety
/// When non-null, `world`, `center` (`3` floats), `half_extents` (`3` floats), and
/// `basis` (`9` column-major floats) must be valid and aligned.
#[no_mangle]
pub unsafe extern "C" fn irige_physics_add_obb_collider(
    world: *mut IrigePhysicsWorld,
    center: *const f32,
    half_extents: *const f32,
    basis: *const f32,
) -> i32 {
    let Some(w) = (unsafe { world.as_mut() }) else {
        return 0;
    };
    if center.is_null() || half_extents.is_null() || w.colliders.len() >= w.capacity {
        return 0;
    }

    // SAFETY: Non-null checks above; caller provides 3 floats for center and half_extents.
    let c = unsafe { core::slice::from_raw_parts(center, 3) };
    let h_in = unsafe { core::slice::from_raw_parts(half_extents, 3) };
    if c.iter().chain(h_in.iter()).any(|v| !v.is_finite()) {
        return 0;
    }
    if h_in[0] <= 0.0 || h_in[1] <= 0.0 || h_in[2] <= 0.0 {
        return 0;
    }

    let (u0, u1, u2) = if !basis.is_null() {
        // SAFETY: Caller provides 9 floats when `basis` is non-null.
        let b = unsafe { core::slice::from_raw_parts(basis, 9) };
        if b.iter().any(|v| !v.is_finite()) {
            ([1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.0])
        } else {
            let e0 = norm3_or([b[0], b[1], b[2]], [1.0, 0.0, 0.0]);
            let e1_raw = [b[3], b[4], b[5]];
            let e1 = norm3_or(sub3(e1_raw, mul3(e0, dot3(e1_raw, e0))), [0.0, 1.0, 0.0]);
            let e2 = norm3_or(cross3(e0, e1), [0.0, 0.0, 1.0]);
            (e0, e1, e2)
        }
    } else {
        ([1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.0])
    };

    let half = [h_in[0].max(0.005), h_in[1].max(0.005), h_in[2].max(0.005)];
    let extent_x = u0[0].abs() * half[0] + u1[0].abs() * half[1] + u2[0].abs() * half[2];
    let extent_z = u0[2].abs() * half[0] + u1[2].abs() * half[1] + u2[2].abs() * half[2];

    w.colliders.push(ObbCollider {
        center: [c[0], c[1], c[2]],
        half,
        axes: [u0, u1, u2],
        min_xz: [c[0] - extent_x, c[2] - extent_z],
        max_xz: [c[0] + extent_x, c[2] + extent_z],
    });
    1
}

/// Rebuilds the pre-allocated 2D Spatial Hash Grid in place with zero heap allocations.
///
/// # Safety
/// If non-null, `world` must point to a valid `IrigePhysicsWorld`.
#[no_mangle]
pub unsafe extern "C" fn irige_physics_rebuild_grid(world: *mut IrigePhysicsWorld) {
    if let Some(w) = unsafe { world.as_mut() } {
        w.rebuild_grid();
    }
}

/// Rebuilds/synchronizes the pre-baked `256x256` L2-cached heightmap inside `world`
/// only when terrain parameters changed. Performs zero heap allocations.
///
/// # Safety
/// If non-null, `world` must point to a valid `IrigePhysicsWorld`.
#[no_mangle]
pub unsafe extern "C" fn irige_physics_sync_heightmap(
    world: *mut IrigePhysicsWorld,
    terrain_world_size: f32,
    terrain_max_height: f32,
    terrain_seed: u32,
    terrain_octaves: u32,
) {
    if let Some(w) = unsafe { world.as_mut() } {
        w.heightmap
            .sync(terrain_world_size, terrain_max_height, terrain_seed, terrain_octaves, None);
    }
}

/// Advances a `CharacterBody3D` capsule against deterministic terrain and spatial-hash OBBs.
///
/// # Safety
/// If non-null, `world`, `input`, and `io_state` must point to valid, aligned structs.
#[no_mangle]
pub unsafe extern "C" fn irige_physics_step_character(
    world: *const IrigePhysicsWorld,
    input: *const IrigeCharacterInput,
    io_state: *mut IrigeCharacterState,
) {
    let Some(inp) = (unsafe { input.as_ref() }) else {
        return;
    };
    let Some(st) = (unsafe { io_state.as_mut() }) else {
        return;
    };
    let w_ref = unsafe { world.as_ref() };
    step_character_internal(w_ref, inp, st);
}

/// Casts a collision-aware spring-arm ray against terrain and spatial-hash OBB colliders.
///
/// # Safety
/// `origin` and `dir` must point to 3 readable floats when non-null.
#[no_mangle]
pub unsafe extern "C" fn irige_physics_raycast_spring_arm(
    world: *const IrigePhysicsWorld,
    origin: *const f32,
    dir: *const f32,
    max_distance: f32,
    probe_radius: f32,
    terrain_world_size: f32,
    terrain_max_height: f32,
    terrain_seed: u32,
    terrain_octaves: u32,
) -> f32 {
    if origin.is_null() || dir.is_null() {
        return max_distance.max(0.0);
    }
    // SAFETY: Caller provides 3 readable floats for both origin and dir.
    let o = unsafe { core::slice::from_raw_parts(origin, 3) };
    let d = unsafe { core::slice::from_raw_parts(dir, 3) };
    let w_ref = unsafe { world.as_ref() };
    raycast_spring_arm_internal(
        w_ref,
        [o[0], o[1], o[2]],
        [d[0], d[1], d[2]],
        max_distance,
        probe_radius,
        terrain_world_size,
        terrain_max_height,
        terrain_seed,
        terrain_octaves,
    )
}
