//! Spatial-Hash static OBB collision grid, CharacterBody3D move-and-slide controller,
//! and collision-aware spring-arm raycasting for Irige Game Engine.

use crate::heightmap::IrigeHeightmap;
use crate::{sample_terrain_height_core, sanitize_terrain_args, DEFAULT_OCTAVES};

/// Fixed upper bound on static OBB colliders (`IRIGE_PHYSICS_MAX_COLLIDERS`).
pub const IRIGE_PHYSICS_MAX_COLLIDERS: u32 = 1024;

const MAX_COLLIDERS: usize = IRIGE_PHYSICS_MAX_COLLIDERS as usize;
const GRID_DIM: usize = 64;
const GRID_MASK: i32 = (GRID_DIM as i32) - 1;
const GRID_BUCKETS: usize = GRID_DIM * GRID_DIM;
const CELL_SIZE: f32 = 8.0;
const MAX_GRID_ENTRIES: usize = 8192;
const MAX_CELLS_PER_COLLIDER: i32 = 25;
const COYOTE_TIME_SEC: f32 = 0.12;
const SOLVER_ITERATIONS: usize = 4;

/// Per-step character controller inputs matching `include/irige/c_api.h`.
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct IrigeCharacterInput {
    pub move_dir_xz: [f32; 2],
    pub dt: f32,
    pub move_speed: f32,
    pub sprint_speed: f32,
    pub jump_velocity: f32,
    pub gravity: f32,
    pub max_slope_deg: f32,
    pub capsule_radius: f32,
    pub capsule_height: f32,
    pub terrain_world_size: f32,
    pub terrain_max_height: f32,
    pub terrain_seed: u32,
    pub terrain_octaves: u32,
    pub jump_pressed: u8,
    pub sprint: u8,
    pub reserved0: u8,
    pub reserved1: u8,
}

impl Default for IrigeCharacterInput {
    fn default() -> Self {
        Self {
            move_dir_xz: [0.0, 0.0],
            dt: 1.0 / 60.0,
            move_speed: 7.0,
            sprint_speed: 12.0,
            jump_velocity: 8.5,
            gravity: 22.0,
            max_slope_deg: 45.0,
            capsule_radius: 0.42,
            capsule_height: 1.80,
            terrain_world_size: 360.0,
            terrain_max_height: 48.0,
            terrain_seed: 1337,
            terrain_octaves: DEFAULT_OCTAVES,
            jump_pressed: 0,
            sprint: 0,
            reserved0: 0,
            reserved1: 0,
        }
    }
}

/// Persistent character controller state updated in place by `irige_physics_step_character`.
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct IrigeCharacterState {
    pub position: [f32; 3],
    pub velocity: [f32; 3],
    pub floor_normal: [f32; 3],
    pub coyote_timer: f32,
    pub is_grounded: u8,
    pub on_steep_slope: u8,
    pub reserved0: u8,
    pub reserved1: u8,
}

impl Default for IrigeCharacterState {
    fn default() -> Self {
        Self {
            position: [0.0, 0.0, 0.0],
            velocity: [0.0, 0.0, 0.0],
            floor_normal: [0.0, 1.0, 0.0],
            coyote_timer: 0.0,
            is_grounded: 0,
            on_steep_slope: 0,
            reserved0: 0,
            reserved1: 0,
        }
    }
}

#[derive(Debug, Clone, Copy)]
struct ObbCollider {
    center: [f32; 3],
    half: [f32; 3],
    axes: [[f32; 3]; 3],
    min_xz: [f32; 2],
    max_xz: [f32; 2],
}

/// Pre-allocated fixed-capacity static OBB physics world and 2D Spatial Hash Grid.
pub struct IrigePhysicsWorld {
    capacity: usize,
    colliders: Vec<ObbCollider>,
    cell_heads: Vec<i32>,
    entries_col: Vec<u16>,
    entries_next: Vec<i32>,
    large_colliders: Vec<u16>,
    heightmap: IrigeHeightmap,
}

impl IrigePhysicsWorld {
    fn with_capacity(capacity: usize) -> Self {
        let cap = capacity.clamp(1, MAX_COLLIDERS);
        Self {
            capacity: cap,
            colliders: Vec::with_capacity(cap),
            cell_heads: vec![-1; GRID_BUCKETS],
            entries_col: Vec::with_capacity(MAX_GRID_ENTRIES),
            entries_next: Vec::with_capacity(MAX_GRID_ENTRIES),
            large_colliders: Vec::with_capacity(cap),
            heightmap: IrigeHeightmap::new(),
        }
    }

    fn clear(&mut self) {
        self.colliders.clear();
        self.cell_heads.fill(-1);
        self.entries_col.clear();
        self.entries_next.clear();
        self.large_colliders.clear();
    }

    fn rebuild_grid(&mut self) {
        self.cell_heads.fill(-1);
        self.entries_col.clear();
        self.entries_next.clear();
        self.large_colliders.clear();

        for (idx, col) in self.colliders.iter().enumerate() {
            let cx0 = (col.min_xz[0] / CELL_SIZE).floor() as i32;
            let cx1 = (col.max_xz[0] / CELL_SIZE).floor() as i32;
            let cz0 = (col.min_xz[1] / CELL_SIZE).floor() as i32;
            let cz1 = (col.max_xz[1] / CELL_SIZE).floor() as i32;

            let span_x = cx1.saturating_sub(cx0).saturating_add(1);
            let span_z = cz1.saturating_sub(cz0).saturating_add(1);
            let cell_total = span_x.saturating_mul(span_z);

            if cell_total <= 0
                || cell_total > MAX_CELLS_PER_COLLIDER
                || self.entries_col.len() + (cell_total as usize) > MAX_GRID_ENTRIES
            {
                if self.large_colliders.len() < self.capacity {
                    self.large_colliders.push(idx as u16);
                }
                continue;
            }

            for cz in cz0..=cz1 {
                for cx in cx0..=cx1 {
                    let bx = (cx & GRID_MASK) as usize;
                    let bz = (cz & GRID_MASK) as usize;
                    let bucket = bx | (bz << 6);
                    let entry_idx = self.entries_col.len() as i32;
                    let prev_head = self.cell_heads[bucket];
                    self.entries_col.push(idx as u16);
                    self.entries_next.push(prev_head);
                    self.cell_heads[bucket] = entry_idx;
                }
            }
        }
    }

    #[inline]
    fn visit_candidates<F: FnMut(&ObbCollider)>(
        &self,
        min_x: f32,
        max_x: f32,
        min_z: f32,
        max_z: f32,
        mut visit: F,
    ) {
        if self.colliders.is_empty() {
            return;
        }
        let mut visited = [0u64; MAX_COLLIDERS / 64];

        for &large_idx in &self.large_colliders {
            let idx = large_idx as usize;
            let word = idx >> 6;
            let mask = 1u64 << (idx & 63);
            if (visited[word] & mask) == 0 {
                visited[word] |= mask;
                visit(&self.colliders[idx]);
            }
        }

        let cx0 = (min_x / CELL_SIZE).floor() as i32;
        let cx1 = (max_x / CELL_SIZE).floor() as i32;
        let cz0 = (min_z / CELL_SIZE).floor() as i32;
        let cz1 = (max_z / CELL_SIZE).floor() as i32;

        let span_x = cx1.saturating_sub(cx0).saturating_add(1);
        let span_z = cz1.saturating_sub(cz0).saturating_add(1);
        if span_x.saturating_mul(span_z) >= GRID_BUCKETS as i32 {
            for (idx, col) in self.colliders.iter().enumerate() {
                let word = idx >> 6;
                let mask = 1u64 << (idx & 63);
                if (visited[word] & mask) == 0 {
                    visited[word] |= mask;
                    visit(col);
                }
            }
            return;
        }

        for cz in cz0..=cz1 {
            let bz = (cz & GRID_MASK) as usize;
            for cx in cx0..=cx1 {
                let bx = (cx & GRID_MASK) as usize;
                let bucket = bx | (bz << 6);
                let mut cur = self.cell_heads[bucket];
                while cur >= 0 {
                    let e = cur as usize;
                    let idx = self.entries_col[e] as usize;
                    let word = idx >> 6;
                    let mask = 1u64 << (idx & 63);
                    if (visited[word] & mask) == 0 {
                        visited[word] |= mask;
                        visit(&self.colliders[idx]);
                    }
                    cur = self.entries_next[e];
                }
            }
        }
    }
}

#[inline]
fn dot3(a: [f32; 3], b: [f32; 3]) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

#[inline]
fn add3(a: [f32; 3], b: [f32; 3]) -> [f32; 3] {
    [a[0] + b[0], a[1] + b[1], a[2] + b[2]]
}

#[inline]
fn sub3(a: [f32; 3], b: [f32; 3]) -> [f32; 3] {
    [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
}

#[inline]
fn mul3(v: [f32; 3], s: f32) -> [f32; 3] {
    [v[0] * s, v[1] * s, v[2] * s]
}

#[inline]
fn cross3(a: [f32; 3], b: [f32; 3]) -> [f32; 3] {
    [
        a[1] * b[2] - a[2] * b[1],
        a[2] * b[0] - a[0] * b[2],
        a[0] * b[1] - a[1] * b[0],
    ]
}

#[inline]
fn norm3_or(v: [f32; 3], fallback: [f32; 3]) -> [f32; 3] {
    let len_sq = dot3(v, v);
    if len_sq > 1e-10 {
        mul3(v, 1.0 / len_sq.sqrt())
    } else {
        fallback
    }
}

#[inline]
fn world_to_obb_local(col: &ObbCollider, p_world: [f32; 3]) -> [f32; 3] {
    let rel = sub3(p_world, col.center);
    [
        dot3(rel, col.axes[0]),
        dot3(rel, col.axes[1]),
        dot3(rel, col.axes[2]),
    ]
}

#[inline]
fn obb_dir_to_local(col: &ObbCollider, dir_world: [f32; 3]) -> [f32; 3] {
    [
        dot3(dir_world, col.axes[0]),
        dot3(dir_world, col.axes[1]),
        dot3(dir_world, col.axes[2]),
    ]
}

#[inline]
fn obb_local_dir_to_world(col: &ObbCollider, n_local: [f32; 3]) -> [f32; 3] {
    [
        col.axes[0][0] * n_local[0] + col.axes[1][0] * n_local[1] + col.axes[2][0] * n_local[2],
        col.axes[0][1] * n_local[0] + col.axes[1][1] * n_local[1] + col.axes[2][1] * n_local[2],
        col.axes[0][2] * n_local[0] + col.axes[1][2] * n_local[1] + col.axes[2][2] * n_local[2],
    ]
}

#[inline]
fn sample_terrain_height_and_normal(
    x: f32,
    z: f32,
    ws: f32,
    mh: f32,
    seed: u32,
    octaves: u32,
) -> (f32, [f32; 3]) {
    let h = sample_terrain_height_core(x, z, ws, mh, seed, octaves);
    const EPS: f32 = 0.35;
    let h_l = sample_terrain_height_core(x - EPS, z, ws, mh, seed, octaves);
    let h_r = sample_terrain_height_core(x + EPS, z, ws, mh, seed, octaves);
    let h_d = sample_terrain_height_core(x, z - EPS, ws, mh, seed, octaves);
    let h_u = sample_terrain_height_core(x, z + EPS, ws, mh, seed, octaves);
    let n = norm3_or([h_l - h_r, 2.0 * EPS, h_d - h_u], [0.0, 1.0, 0.0]);
    (h, n)
}

#[inline]
fn query_terrain_height(
    world: Option<&IrigePhysicsWorld>,
    x: f32,
    z: f32,
    ws: f32,
    mh: f32,
    seed: u32,
    octaves: u32,
) -> f32 {
    if let Some(pw) = world {
        if pw.heightmap.matches(ws, mh, seed, octaves) {
            return pw.heightmap.sample_height(x, z);
        }
    }
    sample_terrain_height_core(x, z, ws, mh, seed, octaves)
}

#[inline]
fn query_terrain_height_and_normal(
    world: Option<&IrigePhysicsWorld>,
    x: f32,
    z: f32,
    ws: f32,
    mh: f32,
    seed: u32,
    octaves: u32,
) -> (f32, [f32; 3]) {
    if let Some(pw) = world {
        if pw.heightmap.matches(ws, mh, seed, octaves) {
            return pw.heightmap.sample_height_and_normal(x, z);
        }
    }
    sample_terrain_height_and_normal(x, z, ws, mh, seed, octaves)
}

/// Evaluates exact closest point on line segment `a + t * (b - a)` to origin-centered AABB `[-half, +half]`.
/// Returns `Some((world_normal, penetration))` when capsule distance is less than `radius`.
fn capsule_vs_obb(
    cap_a_world: [f32; 3],
    cap_b_world: [f32; 3],
    radius: f32,
    col: &ObbCollider,
) -> Option<([f32; 3], f32)> {
    let a = world_to_obb_local(col, cap_a_world);
    let b = world_to_obb_local(col, cap_b_world);
    let d = sub3(b, a);
    let h = col.half;

    let mut bps = [0.0f32; 8];
    let mut n_bp = 2usize;
    bps[0] = 0.0;
    bps[1] = 1.0;

    if dot3(d, d) > 1e-10 {
        for axis in 0..3 {
            if d[axis].abs() > 1e-7 {
                let t0 = (-h[axis] - a[axis]) / d[axis];
                if t0 > 1e-5 && t0 < 1.0 - 1e-5 && n_bp < bps.len() {
                    bps[n_bp] = t0;
                    n_bp += 1;
                }
                let t1 = (h[axis] - a[axis]) / d[axis];
                if t1 > 1e-5 && t1 < 1.0 - 1e-5 && n_bp < bps.len() {
                    bps[n_bp] = t1;
                    n_bp += 1;
                }
            }
        }
        // Small insertion sort on <= 8 stack elements
        for i in 1..n_bp {
            let key = bps[i];
            let mut j = i;
            while j > 0 && bps[j - 1] > key {
                bps[j] = bps[j - 1];
                j -= 1;
            }
            bps[j] = key;
        }
    }

    let eval_dist_sq = |t: f32| -> f32 {
        let p = [a[0] + d[0] * t, a[1] + d[1] * t, a[2] + d[2] * t];
        let mut sum = 0.0f32;
        for k in 0..3 {
            let c = p[k].clamp(-h[k], h[k]);
            let diff = p[k] - c;
            sum += diff * diff;
        }
        sum
    };

    let mut best_t = 0.0f32;
    let mut best_dist_sq = eval_dist_sq(0.0);

    for seg in 0..(n_bp - 1) {
        let t0 = bps[seg];
        let t1 = bps[seg + 1];
        if t1 <= t0 + 1e-6 {
            let d1 = eval_dist_sq(t1);
            if d1 < best_dist_sq {
                best_dist_sq = d1;
                best_t = t1;
            }
            continue;
        }

        let t_mid = 0.5 * (t0 + t1);
        let mut qa = 0.0f32;
        let mut qb = 0.0f32;
        for k in 0..3 {
            let mid_k = a[k] + d[k] * t_mid;
            if mid_k < -h[k] {
                qa += d[k] * d[k];
                qb += 2.0 * d[k] * (a[k] + h[k]);
            } else if mid_k > h[k] {
                qa += d[k] * d[k];
                qb += 2.0 * d[k] * (a[k] - h[k]);
            }
        }
        if qa > 1e-10 {
            let t_opt = (-qb / (2.0 * qa)).clamp(t0, t1);
            let ds = eval_dist_sq(t_opt);
            if ds < best_dist_sq {
                best_dist_sq = ds;
                best_t = t_opt;
            }
        }
        let ds1 = eval_dist_sq(t1);
        if ds1 < best_dist_sq {
            best_dist_sq = ds1;
            best_t = t1;
        }
    }

    if best_dist_sq >= radius * radius {
        return None;
    }

    let p_seg = [
        a[0] + d[0] * best_t,
        a[1] + d[1] * best_t,
        a[2] + d[2] * best_t,
    ];

    if best_dist_sq > 1e-10 {
        let p_box = [
            p_seg[0].clamp(-h[0], h[0]),
            p_seg[1].clamp(-h[1], h[1]),
            p_seg[2].clamp(-h[2], h[2]),
        ];
        let dist = best_dist_sq.sqrt();
        let n_local = mul3(sub3(p_seg, p_box), 1.0 / dist);
        let pen = radius - dist;
        if pen > 1e-5 {
            let n_world = norm3_or(obb_local_dir_to_world(col, n_local), [0.0, 1.0, 0.0]);
            return Some((n_world, pen));
        }
        return None;
    }

    // Segment center lies inside or flush against box interior: choose shallowest exit face
    let mut best_axis = 0usize;
    let mut min_gap = f32::MAX;
    for k in 0..3 {
        let gap = h[k] - p_seg[k].abs();
        if gap < min_gap {
            min_gap = gap;
            best_axis = k;
        }
    }
    let mut n_local = [0.0f32; 3];
    n_local[best_axis] = if p_seg[best_axis] >= 0.0 { 1.0 } else { -1.0 };
    let pen = radius + min_gap.max(0.0);
    let n_world = norm3_or(obb_local_dir_to_world(col, n_local), [0.0, 1.0, 0.0]);
    Some((n_world, pen))
}

#[inline]
fn ray_aabb_interval(orig: [f32; 3], dir: [f32; 3], half: [f32; 3], max_t: f32) -> Option<f32> {
    let mut t_min = f32::NEG_INFINITY;
    let mut t_max = max_t;
    for k in 0..3 {
        if dir[k].abs() < 1e-7 {
            if orig[k] < -half[k] || orig[k] > half[k] {
                return None;
            }
            continue;
        }
        let inv = 1.0 / dir[k];
        let mut t0 = (-half[k] - orig[k]) * inv;
        let mut t1 = (half[k] - orig[k]) * inv;
        if t0 > t1 {
            core::mem::swap(&mut t0, &mut t1);
        }
        t_min = t_min.max(t0);
        t_max = t_max.min(t1);
        if t_max < t_min {
            return None;
        }
    }
    if t_max < 0.0 {
        return None;
    }
    if t_min >= 0.0 {
        Some(t_min)
    } else {
        // Ray starts inside expanded probe margin: clamp gently instead of snapping behind pivot
        Some(0.0)
    }
}

/// Pure Rust step helper (shared by C ABI and unit tests).
pub(crate) fn step_character_internal(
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

    let mut wish_x = if input.move_dir_xz[0].is_finite() { input.move_dir_xz[0] } else { 0.0 };
    let mut wish_z = if input.move_dir_xz[1].is_finite() { input.move_dir_xz[1] } else { 0.0 };
    let wish_len = (wish_x * wish_x + wish_z * wish_z).sqrt();
    if wish_len > 1.0 {
        wish_x /= wish_len;
        wish_z /= wish_len;
    }

    // If currently pressed against an overly steep slope, redirect uphill horizontal desire sideways/downhill
    if state.on_steep_slope != 0 && state.is_grounded == 0 {
        let (_, n_cur) = query_terrain_height_and_normal(world, state.position[0], state.position[2], ws, mh, tseed, toct);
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
        if was_grounded { 18.0f32 } else { 8.0f32 }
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
        let jv = if input.jump_velocity.is_finite() { input.jump_velocity.max(0.0) } else { 8.5 };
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

    // Iterative Capsule-vs-OBB move_and_slide solver (queried from Spatial Hash Grid)
    if let Some(pw) = world {
        for _ in 0..SOLVER_ITERATIONS {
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
                        pos = add3(pos, mul3(n_world, pen));
                        let vn = dot3(vel, n_world);
                        if vn < 0.0 {
                            vel = sub3(vel, mul3(n_world, vn));
                        }
                        if n_world[1] >= slope_cos && vel[1] <= 0.25 && !jumped_this_step {
                            grounded_now = true;
                            best_floor_normal = n_world;
                        }
                    }
                },
            );
        }
    }

    // Capsule-vs-Terrain resolution + slope limit enforcement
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
        // Check again if terrain push landed back on walkable ground
        let (h_after, n_after) = query_terrain_height_and_normal(world, pos[0], pos[2], ws, mh, tseed, toct);
        if n_after[1] >= slope_cos {
            let ny_a = n_after[1].max(0.05);
            let sup_a = h_after + radius * (1.0 / ny_a - 1.0);
            if pos[1] < sup_a {
                pos[1] = sup_a;
            }
        } else if pos[1] < h_after {
            // Keep capsule center outside terrain even on extreme cliffs
            let pen2 = radius - ((pos[1] + radius - h_after) * n_after[1]);
            if pen2 > 0.0 {
                pos = add3(pos, mul3(n_after, pen2));
            }
        }
    }

    // Final OBB cleanup pass in case terrain push shifted capsule against a nearby OBB
    if let Some(pw) = world {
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
                    pos = add3(pos, mul3(n_world, pen));
                    let vn = dot3(vel, n_world);
                    if vn < 0.0 {
                        vel = sub3(vel, mul3(n_world, vn));
                    }
                    if n_world[1] >= slope_cos && vel[1] <= 0.25 && !jumped_this_step {
                        grounded_now = true;
                        best_floor_normal = n_world;
                    }
                }
            },
        );
    }

    state.position = pos;
    state.velocity = vel;
    state.floor_normal = best_floor_normal;
    state.is_grounded = u8::from(grounded_now);
    state.on_steep_slope = u8::from(steep_now);
}

pub(crate) fn raycast_spring_arm_internal(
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

    // 1. Check OBB colliders along ray segment via Spatial Hash Grid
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
                    // Origin lies within padded surface shell; pull inward only if box lies ahead of ray
                    let to_center = sub3(col.center, origin);
                    if dot3(to_center, dir) > 0.0 {
                        best_t = best_t.min(min_safe);
                    }
                }
            }
        });
    }

    // 2. Check deterministic terrain heightfield along ray segment + binary refinement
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

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn spatial_hash_insertion_query_and_clear_zero_overflow() {
        let pw = irige_physics_create(0);
        assert!(!pw.is_null());
        unsafe {
            assert_eq!(irige_physics_collider_count(pw), 0);

            let ident = [1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0];
            let c1 = [2.0, 5.0, 3.0];
            let h1 = [1.5, 4.0, 1.5];
            assert_eq!(irige_physics_add_obb_collider(pw, c1.as_ptr(), h1.as_ptr(), ident.as_ptr()), 1);

            let c2 = [120.0, 5.0, -95.0];
            let h2 = [2.0, 4.0, 2.0];
            assert_eq!(irige_physics_add_obb_collider(pw, c2.as_ptr(), h2.as_ptr(), ident.as_ptr()), 1);

            irige_physics_rebuild_grid(pw);
            assert_eq!(irige_physics_collider_count(pw), 2);

            let mut near_hits = 0usize;
            (&*pw).visit_candidates(0.0, 4.0, 0.0, 5.0, |col| {
                near_hits += 1;
                assert!((col.center[0] - 2.0).abs() < 1e-5);
            });
            assert_eq!(near_hits, 1);

            irige_physics_clear_colliders(pw);
            assert_eq!(irige_physics_collider_count(pw), 0);
            irige_physics_destroy(pw);
        }
    }

    #[test]
    fn character_gravity_landing_and_jump_arc() {
        let mut inp = IrigeCharacterInput::default();
        let start_ground = sample_terrain_height_core(0.0, 24.0, 360.0, 48.0, 1337, 4);
        let mut st = IrigeCharacterState {
            position: [0.0, start_ground + 6.0, 24.0],
            ..Default::default()
        };

        for _ in 0..90 {
            step_character_internal(None, &inp, &mut st);
        }
        assert_eq!(st.is_grounded, 1);
        assert!(st.velocity[1].abs() < 1e-4);
        assert!(st.position[1] >= start_ground - 0.05);

        let grounded_y = st.position[1];
        inp.jump_pressed = 1;
        step_character_internal(None, &inp, &mut st);
        assert!(st.velocity[1] > 4.0);
        inp.jump_pressed = 0;

        let mut max_y = st.position[1];
        for _ in 0..120 {
            step_character_internal(None, &inp, &mut st);
            max_y = max_y.max(st.position[1]);
        }
        assert!(max_y > grounded_y + 1.0);
        assert_eq!(st.is_grounded, 1);
    }

    #[test]
    fn steep_slope_prevents_climbing_beyond_max_slope_deg() {
        // Locate a genuine steep terrain face > 55 deg on high-relief procedural terrain
        let ws = 360.0f32;
        let mh = 135.0f32;
        let seed = 1337u32;
        let oct = 4u32;
        let mut cliff_x = 0.0f32;
        let mut cliff_z = 0.0f32;
        let mut found = false;
        'search: for iz in -40..=40 {
            for ix in -40..=40 {
                let x = ix as f32 * 2.0;
                let z = iz as f32 * 2.0;
                let (_, n) = sample_terrain_height_and_normal(x, z, ws, mh, seed, oct);
                if n[1] < 0.56 && (n[0] * n[0] + n[2] * n[2]) > 0.25 {
                    cliff_x = x;
                    cliff_z = z;
                    found = true;
                    break 'search;
                }
            }
        }
        assert!(found);

        let (h_cliff, n_cliff) = sample_terrain_height_and_normal(cliff_x, cliff_z, ws, mh, seed, oct);
        // Uphill horizontal direction is opposite the normal's XZ component
        let uphill_len = (n_cliff[0] * n_cliff[0] + n_cliff[2] * n_cliff[2]).sqrt();
        let uphill_x = -n_cliff[0] / uphill_len;
        let uphill_z = -n_cliff[2] / uphill_len;

        let mut st = IrigeCharacterState {
            position: [cliff_x, h_cliff + 0.5, cliff_z],
            on_steep_slope: 1,
            ..Default::default()
        };
        let inp = IrigeCharacterInput {
            move_dir_xz: [uphill_x, uphill_z],
            max_slope_deg: 45.0,
            terrain_world_size: ws,
            terrain_max_height: mh,
            terrain_seed: seed,
            terrain_octaves: oct,
            ..Default::default()
        };

        let mut saw_steep_slide = false;
        let start_y = st.position[1];
        for _ in 0..45 {
            step_character_internal(None, &inp, &mut st);
            if st.on_steep_slope != 0 && st.is_grounded == 0 {
                saw_steep_slide = true;
            }
        }
        // Steep cliff should block uphill climbing, flag steep-slope state, and slide downhill
        assert!(saw_steep_slide);
        assert!(st.position[1] <= start_y + 0.1);
    }

    #[test]
    fn capsule_vs_obb_move_and_slide_prevents_penetration() {
        let pw = irige_physics_create(16);
        assert!(!pw.is_null());
        unsafe {
            let ground_y = sample_terrain_height_core(0.0, 20.0, 360.0, 48.0, 1337, 4);
            let center = [0.0f32, ground_y + 4.0, 20.0f32];
            let half = [2.0f32, 6.0f32, 2.0f32];
            let ident = [1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0];
            assert_eq!(irige_physics_add_obb_collider(pw, center.as_ptr(), half.as_ptr(), ident.as_ptr()), 1);
            irige_physics_rebuild_grid(pw);

            // Walk diagonally into +Z wall from z = 24.0 toward center (0, y, 20)
            let mut st = IrigeCharacterState {
                position: [-0.8, ground_y, 23.0],
                is_grounded: 1,
                ..Default::default()
            };
            let inp = IrigeCharacterInput {
                move_dir_xz: [0.6, -0.8],
                ..Default::default()
            };
            for _ in 0..45 {
                step_character_internal(pw.as_ref(), &inp, &mut st);
            }
            // Must slide past along +X without entering the [ -2..2 ] x [ 18..22 ] solid pillar footprint
            let inside_x = st.position[0] > -2.35 && st.position[0] < 2.35;
            let inside_z = st.position[2] > 17.65 && st.position[2] < 22.35;
            assert!(!(inside_x && inside_z));
            assert!(st.position[0] > 0.5);

            irige_physics_destroy(pw);
        }
    }

    #[test]
    fn spring_arm_raycast_pulls_in_on_obb_and_terrain_obstruction() {
        let pw = irige_physics_create(16);
        assert!(!pw.is_null());
        unsafe {
            let ground_y = sample_terrain_height_core(0.0, 24.0, 360.0, 48.0, 1337, 4);
            let pillar_c = [0.0f32, ground_y + 4.0, 27.5f32];
            let pillar_h = [1.5f32, 5.0f32, 1.0f32];
            let ident = [1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0];
            assert_eq!(irige_physics_add_obb_collider(pw, pillar_c.as_ptr(), pillar_h.as_ptr(), ident.as_ptr()), 1);
            irige_physics_rebuild_grid(pw);

            let origin = [0.0f32, ground_y + 1.5, 24.0f32];
            let back_dir = [0.0f32, 0.0, 1.0f32];
            let obstructed = irige_physics_raycast_spring_arm(
                pw, origin.as_ptr(), back_dir.as_ptr(), 8.0, 0.25, 360.0, 48.0, 1337, 4);
            // Pillar front is at z = 26.5 -> padded front at 26.25 -> distance ~2.25m (< 8.0m)
            assert!(obstructed < 3.0 && obstructed >= 0.35);

            let clear_dir = [0.0f32, 0.3, -1.0f32];
            let clear = irige_physics_raycast_spring_arm(
                pw, origin.as_ptr(), clear_dir.as_ptr(), 8.0, 0.25, 360.0, 48.0, 1337, 4);
            assert!((clear - 8.0).abs() < 1e-4);

            // Ray sloping into terrain must clamp above terrain height
            let down_dir = [0.0f32, -0.9, 0.2f32];
            let terr_hit = irige_physics_raycast_spring_arm(
                core::ptr::null(), origin.as_ptr(), down_dir.as_ptr(), 8.0, 0.25, 360.0, 48.0, 1337, 4);
            assert!(terr_hit < 2.2);

            irige_physics_destroy(pw);
        }
    }

    #[test]
    fn cached_heightmap_character_grounding_and_raycast_work_accurately() {
        let pw = irige_physics_create(16);
        assert!(!pw.is_null());
        unsafe {
            irige_physics_sync_heightmap(core::ptr::null_mut(), 360.0, 48.0, 1337, 4);
            irige_physics_sync_heightmap(pw, 360.0, 48.0, 1337, 4);
            assert!((&*pw).heightmap.matches(360.0, 48.0, 1337, 4));

            let expected_h = (&*pw).heightmap.sample_height(14.5, -22.0);
            let mut st = IrigeCharacterState {
                position: [14.5, expected_h + 4.0, -22.0],
                ..Default::default()
            };
            let inp = IrigeCharacterInput::default();
            for _ in 0..90 {
                irige_physics_step_character(pw, &inp, &mut st);
            }
            assert_eq!(st.is_grounded, 1);
            assert!((st.position[1] - expected_h).abs() < 0.05);

            let origin = [14.5f32, expected_h + 1.5, -22.0];
            let down_dir = [0.0f32, -1.0, 0.0];
            let hit = irige_physics_raycast_spring_arm(
                pw, origin.as_ptr(), down_dir.as_ptr(), 8.0, 0.25, 360.0, 48.0, 1337, 4);
            assert!(hit < 1.5 && hit >= 0.35);

            irige_physics_destroy(pw);
        }
    }
}
