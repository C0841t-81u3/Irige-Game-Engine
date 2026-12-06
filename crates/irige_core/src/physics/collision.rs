//! Vector math, terrain queries, capsule-vs-OBB contact solver, and OBB raycasts.

use super::{IrigePhysicsWorld, ObbCollider};
use crate::sample_terrain_height_core;

#[inline]
pub(super) fn dot3(a: [f32; 3], b: [f32; 3]) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

#[inline]
pub(super) fn add3(a: [f32; 3], b: [f32; 3]) -> [f32; 3] {
    [a[0] + b[0], a[1] + b[1], a[2] + b[2]]
}

#[inline]
pub(super) fn sub3(a: [f32; 3], b: [f32; 3]) -> [f32; 3] {
    [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
}

#[inline]
pub(super) fn mul3(v: [f32; 3], s: f32) -> [f32; 3] {
    [v[0] * s, v[1] * s, v[2] * s]
}

#[inline]
pub(super) fn cross3(a: [f32; 3], b: [f32; 3]) -> [f32; 3] {
    [
        a[1] * b[2] - a[2] * b[1],
        a[2] * b[0] - a[0] * b[2],
        a[0] * b[1] - a[1] * b[0],
    ]
}

#[inline]
pub(super) fn norm3_or(v: [f32; 3], fallback: [f32; 3]) -> [f32; 3] {
    let len_sq = dot3(v, v);
    if len_sq > 1e-10 {
        mul3(v, 1.0 / len_sq.sqrt())
    } else {
        fallback
    }
}

#[inline]
pub(super) fn world_to_obb_local(col: &ObbCollider, p_world: [f32; 3]) -> [f32; 3] {
    let rel = sub3(p_world, col.center);
    [
        dot3(rel, col.axes[0]),
        dot3(rel, col.axes[1]),
        dot3(rel, col.axes[2]),
    ]
}

#[inline]
pub(super) fn obb_dir_to_local(col: &ObbCollider, dir_world: [f32; 3]) -> [f32; 3] {
    [
        dot3(dir_world, col.axes[0]),
        dot3(dir_world, col.axes[1]),
        dot3(dir_world, col.axes[2]),
    ]
}

#[inline]
pub(super) fn obb_local_dir_to_world(col: &ObbCollider, n_local: [f32; 3]) -> [f32; 3] {
    [
        col.axes[0][0] * n_local[0] + col.axes[1][0] * n_local[1] + col.axes[2][0] * n_local[2],
        col.axes[0][1] * n_local[0] + col.axes[1][1] * n_local[1] + col.axes[2][1] * n_local[2],
        col.axes[0][2] * n_local[0] + col.axes[1][2] * n_local[1] + col.axes[2][2] * n_local[2],
    ]
}

#[inline]
pub(super) fn sample_terrain_height_and_normal(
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
pub(super) fn query_terrain_height(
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
pub(super) fn query_terrain_height_and_normal(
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
pub(super) fn capsule_vs_obb(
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
pub(super) fn ray_aabb_interval(
    orig: [f32; 3],
    dir: [f32; 3],
    half: [f32; 3],
    max_t: f32,
) -> Option<f32> {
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
        Some(0.0)
    }
}
