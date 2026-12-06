//! CharacterBody3D move-and-slide controller and collision-aware spring-arm raycast.

use super::collision::{
    add3, capsule_vs_obb, dot3, mul3, norm3_or, obb_dir_to_local, query_terrain_height,
    query_terrain_height_and_normal, ray_aabb_interval, sub3, world_to_obb_local,
};
use super::{IrigeCharacterInput, IrigeCharacterState, IrigePhysicsWorld};
use crate::sanitize_terrain_args;

const COYOTE_TIME_SEC: f32 = 0.12;
const SOLVER_ITERATIONS: usize = 4;

fn solve_obb_contacts(
    world: Option<&IrigePhysicsWorld>,
    pos: &mut [f32; 3],
    vel: &mut [f32; 3],
    radius: f32,
    height: f32,
    slope_cos: f32,
    jumped_this_step: bool,
    grounded_now: &mut bool,
    best_floor_normal: &mut [f32; 3],
) {
    let Some(pw) = world else {
        return;
    };
    let query_margin = radius + 0.5;
    pw.visit_candidates(
        pos[0] - query_margin,
        pos[0] + query_margin,
        pos[2] - query_margin,
        pos[2] + query_margin,
        |col| {
            let cap_a = [pos[0], pos[1] + radius, pos[2]];
            let cap_b = [pos[0], pos[1] + height - radius, pos[2]];
            if let Some((n_world, pen)) = capsule_vs_obb(cap_a, cap_b, radius, col) {
                *pos = add3(*pos, mul3(n_world, pen));
                let vn = dot3(*vel, n_world);
                if vn < 0.0 {
                    *vel = sub3(*vel, mul3(n_world, vn));
                }
                if n_world[1] >= slope_cos && vel[1] <= 0.25 && !jumped_this_step {
                    *grounded_now = true;
                    *best_floor_normal = n_world;
                }
            }
        },
    );
}

/// Pure Rust character step helper (shared by C ABI and unit tests).
pub(super) fn step_character_internal(
    world: Option<&IrigePhysicsWorld>,
    input: &IrigeCharacterInput,
    state: &mut IrigeCharacterState,
) {
    let dt = if input.dt.is_finite() && input.dt > 0.0 {
        input.dt.min(0.1)
    } else {
        return;
    };

    for v in state.position.iter_mut().chain(state.velocity.iter_mut()) {
        if !v.is_finite() {
            *v = 0.0;
        }
    }

    let radius = if input.capsule_radius.is_finite() {
        input.capsule_radius.clamp(0.1, 4.0)
    } else {
        0.42
    };
    let height = if input.capsule_height.is_finite() {
        input.capsule_height.max(radius * 2.0 + 0.05)
    } else {
        1.80
    };
    let gravity = if input.gravity.is_finite() && input.gravity >= 0.0 {
        input.gravity
    } else {
        22.0
    };
    let max_slope_deg = if input.max_slope_deg.is_finite() {
        input.max_slope_deg.clamp(5.0, 89.0)
    } else {
        45.0
    };
    let slope_cos = max_slope_deg.to_radians().cos();

    let (ws, mh, tseed, toct) = sanitize_terrain_args(
        input.terrain_world_size,
        input.terrain_max_height,
        input.terrain_seed,
        input.terrain_octaves,
    );

    let speed = if input.sprint != 0 && input.sprint_speed.is_finite() && input.sprint_speed > 0.0 {
        input.sprint_speed
    } else if input.move_speed.is_finite() && input.move_speed >= 0.0 {
        input.move_speed
    } else {
        7.0
    };

    let mut wish_x = if input.move_dir_xz[0].is_finite() {
        input.move_dir_xz[0]
    } else {
        0.0
    };
    let mut wish_z = if input.move_dir_xz[1].is_finite() {
        input.move_dir_xz[1]
    } else {
        0.0
    };
    let wish_len = (wish_x * wish_x + wish_z * wish_z).sqrt();
    if wish_len > 1.0 {
        wish_x /= wish_len;
        wish_z /= wish_len;
    }

    if state.on_steep_slope != 0 && state.is_grounded == 0 {
        let (_, n_cur) = query_terrain_height_and_normal(
            world,
            state.position[0],
            state.position[2],
            ws,
            mh,
            tseed,
            toct,
        );
        let nxz_len = (n_cur[0] * n_cur[0] + n_cur[2] * n_cur[2]).sqrt();
        if nxz_len > 1e-4 {
            let nx = n_cur[0] / nxz_len;
            let nz = n_cur[2] / nxz_len;
            let into_cliff = wish_x * nx + wish_z * nz;
            if into_cliff < 0.0 {
                wish_x -= nx * into_cliff;
                wish_z -= nz * into_cliff;
            }
        }
    }

    let was_grounded = state.is_grounded != 0;
    if was_grounded {
        state.coyote_timer = COYOTE_TIME_SEC;
    } else {
        state.coyote_timer = (state.coyote_timer - dt).max(0.0);
    }

    let target_vx = wish_x * speed;
    let target_vz = wish_z * speed;
    let rate = if wish_len > 1e-4 {
        if was_grounded {
            18.0f32
        } else {
            8.0f32
        }
    } else if was_grounded {
        22.0f32
    } else {
        2.5f32
    };
    let blend = 1.0 - (-rate * dt).exp();
    state.velocity[0] += (target_vx - state.velocity[0]) * blend;
    state.velocity[2] += (target_vz - state.velocity[2]) * blend;

    let mut jumped_this_step = false;
    if input.jump_pressed != 0
        && (was_grounded || state.coyote_timer > 0.0)
        && state.on_steep_slope == 0
    {
        let jv = if input.jump_velocity.is_finite() {
            input.jump_velocity.max(0.0)
        } else {
            8.5
        };
        state.velocity[1] = jv;
        state.coyote_timer = 0.0;
        jumped_this_step = true;
    }

    state.velocity[1] = (state.velocity[1] - gravity * dt).max(-80.0);

    let mut pos = add3(state.position, mul3(state.velocity, dt));
    let mut vel = state.velocity;

    let half_bound = ws * 0.495;
    pos[0] = pos[0].clamp(-half_bound, half_bound);
    pos[2] = pos[2].clamp(-half_bound, half_bound);

    let mut grounded_now = false;
    let mut steep_now = false;
    let mut best_floor_normal = [0.0f32, 1.0, 0.0];

    for _ in 0..SOLVER_ITERATIONS {
        solve_obb_contacts(
            world,
            &mut pos,
            &mut vel,
            radius,
            height,
            slope_cos,
            jumped_this_step,
            &mut grounded_now,
            &mut best_floor_normal,
        );
    }

    let (h0, n_terr) = query_terrain_height_and_normal(world, pos[0], pos[2], ws, mh, tseed, toct);
    let ny = n_terr[1].max(0.05);
    let support_y = h0 + radius * (1.0 / ny - 1.0);
    let sphere_center_y = pos[1] + radius;
    let plane_dist = (sphere_center_y - h0) * n_terr[1];

    if n_terr[1] >= slope_cos {
        let snap_dist = if was_grounded && !jumped_this_step && vel[1] <= 0.1 {
            0.18
        } else {
            0.0
        };
        if pos[1] <= support_y + snap_dist {
            pos[1] = support_y;
            if vel[1] < 0.0 {
                vel[1] = 0.0;
            }
            grounded_now = true;
            best_floor_normal = n_terr;
        }
    } else if plane_dist < radius + 0.02 || pos[1] < h0 {
        steep_now = true;
        if plane_dist < radius {
            let pen = radius - plane_dist;
            pos = add3(pos, mul3(n_terr, pen));
        }
        let vn = dot3(vel, n_terr);
        if vn < 0.0 {
            vel = sub3(vel, mul3(n_terr, vn));
        }
        let (h_after, n_after) =
            query_terrain_height_and_normal(world, pos[0], pos[2], ws, mh, tseed, toct);
        if n_after[1] >= slope_cos {
            let ny_a = n_after[1].max(0.05);
            let sup_a = h_after + radius * (1.0 / ny_a - 1.0);
            if pos[1] < sup_a {
                pos[1] = sup_a;
            }
        } else if pos[1] < h_after {
            let pen2 = radius - ((pos[1] + radius - h_after) * n_after[1]);
            if pen2 > 0.0 {
                pos = add3(pos, mul3(n_after, pen2));
            }
        }
    }

    solve_obb_contacts(
        world,
        &mut pos,
        &mut vel,
        radius,
        height,
        slope_cos,
        jumped_this_step,
        &mut grounded_now,
        &mut best_floor_normal,
    );

    state.position = pos;
    state.velocity = vel;
    state.floor_normal = best_floor_normal;
    state.is_grounded = u8::from(grounded_now);
    state.on_steep_slope = u8::from(steep_now);
}

#[allow(clippy::too_many_arguments)]
pub(super) fn raycast_spring_arm_internal(
    world: Option<&IrigePhysicsWorld>,
    origin: [f32; 3],
    dir_raw: [f32; 3],
    max_distance: f32,
    probe_radius: f32,
    terrain_world_size: f32,
    terrain_max_height: f32,
    terrain_seed: u32,
    terrain_octaves: u32,
) -> f32 {
    if !max_distance.is_finite() || max_distance <= 0.0 {
        return 0.0;
    }
    for &c in origin.iter().chain(dir_raw.iter()) {
        if !c.is_finite() {
            return max_distance;
        }
    }

    let dir = norm3_or(dir_raw, [0.0, 0.0, 1.0]);
    let pad = if probe_radius.is_finite() && probe_radius >= 0.0 {
        probe_radius.min(1.5)
    } else {
        0.25
    };
    let min_safe = 0.35f32.min(max_distance);
    let mut best_t = max_distance;

    if let Some(pw) = world {
        let end = add3(origin, mul3(dir, max_distance));
        let min_x = origin[0].min(end[0]) - pad - 0.5;
        let max_x = origin[0].max(end[0]) + pad + 0.5;
        let min_z = origin[2].min(end[2]) - pad - 0.5;
        let max_z = origin[2].max(end[2]) + pad + 0.5;

        pw.visit_candidates(min_x, max_x, min_z, max_z, |col| {
            let local_orig = world_to_obb_local(col, origin);
            let local_dir = obb_dir_to_local(col, dir);
            let inflated_half = [col.half[0] + pad, col.half[1] + pad, col.half[2] + pad];
            if let Some(hit_t) = ray_aabb_interval(local_orig, local_dir, inflated_half, best_t) {
                if hit_t > 0.0 {
                    best_t = best_t.min(hit_t);
                } else {
                    let to_center = sub3(col.center, origin);
                    if dot3(to_center, dir) > 0.0 {
                        best_t = best_t.min(min_safe);
                    }
                }
            }
        });
    }

    let (ws, mh, tseed, toct) = sanitize_terrain_args(
        terrain_world_size,
        terrain_max_height,
        terrain_seed,
        terrain_octaves,
    );
    const TERRAIN_STEPS: usize = 24;
    let mut prev_t = 0.0f32;
    for step in 1..=TERRAIN_STEPS {
        let t = best_t * (step as f32 / TERRAIN_STEPS as f32);
        let pt = add3(origin, mul3(dir, t));
        let th = query_terrain_height(world, pt[0], pt[2], ws, mh, tseed, toct) + pad;
        if pt[1] < th {
            let mut lo = prev_t;
            let mut hi = t;
            for _ in 0..5 {
                let mid = 0.5 * (lo + hi);
                let mp = add3(origin, mul3(dir, mid));
                let mh_pt = query_terrain_height(world, mp[0], mp[2], ws, mh, tseed, toct) + pad;
                if mp[1] < mh_pt {
                    hi = mid;
                } else {
                    lo = mid;
                }
            }
            best_t = best_t.min(lo);
            break;
        }
        prev_t = t;
    }

    best_t.clamp(min_safe, max_distance)
}
