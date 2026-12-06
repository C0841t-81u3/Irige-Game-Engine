//! Pre-baked 256x256 (~256 KB) L2-cached terrain heightmap for O(1) bilinear height
//! and central-difference normal queries across ECS simulation and physics grounding.

use crate::pool::WorkerPool;
use crate::{sample_terrain_height_core, sanitize_terrain_args};

/// Resolution along each axis of the cached heightmap (`256 x 256 x 4B = 262,144 B` ~ 256 KB).
pub const HEIGHTMAP_RES: usize = 256;
pub const HEIGHTMAP_LEN: usize = HEIGHTMAP_RES * HEIGHTMAP_RES;

struct BakeRowPtr(*mut f32);
unsafe impl Send for BakeRowPtr {}
unsafe impl Sync for BakeRowPtr {}

struct BakeCtx {
    heights: BakeRowPtr,
    world_size: f32,
    max_height: f32,
    seed: u32,
    octaves: u32,
}

fn bake_rows_range(ctx: &BakeCtx, z_start: usize, z_end: usize) {
    let half = ctx.world_size * 0.5;
    let step = ctx.world_size / ((HEIGHTMAP_RES - 1) as f32);
    let count = z_end - z_start;
    // SAFETY: `[z_start, z_end)` rows are strictly disjoint across worker threads and within `HEIGHTMAP_LEN`.
    let out_rows = unsafe {
        core::slice::from_raw_parts_mut(
            ctx.heights.0.add(z_start * HEIGHTMAP_RES),
            count * HEIGHTMAP_RES,
        )
    };

    for local_z in 0..count {
        let gz = z_start + local_z;
        let z = -half + (gz as f32) * step;
        let row = &mut out_rows[local_z * HEIGHTMAP_RES..(local_z + 1) * HEIGHTMAP_RES];
        for (gx, cell) in row.iter_mut().enumerate() {
            let x = -half + (gx as f32) * step;
            *cell = sample_terrain_height_core(
                x,
                z,
                ctx.world_size,
                ctx.max_height,
                ctx.seed,
                ctx.octaves,
            );
        }
    }
}

/// L2-resident `256x256` float terrain heightmap cache (~256 KB), pre-allocated once.
pub struct IrigeHeightmap {
    heights: Vec<f32>,
    world_size: f32,
    max_height: f32,
    seed: u32,
    octaves: u32,
    valid: bool,
}

impl IrigeHeightmap {
    /// Allocates the fixed 256 KB height grid once.
    pub fn new() -> Self {
        Self {
            heights: vec![0.0f32; HEIGHTMAP_LEN],
            world_size: 0.0,
            max_height: 0.0,
            seed: 0,
            octaves: 0,
            valid: false,
        }
    }

    #[cfg(test)]
    #[inline]
    pub fn is_valid(&self) -> bool {
        self.valid
    }

    #[cfg(test)]
    #[inline]
    pub fn byte_size(&self) -> usize {
        self.heights.len() * core::mem::size_of::<f32>()
    }

    /// Returns true if the cache already matches sanitized `(world_size, max_height, seed, octaves)`.
    #[inline]
    pub fn matches(&self, world_size: f32, max_height: f32, seed: u32, octaves: u32) -> bool {
        let (ws, mh, s, oct) = sanitize_terrain_args(world_size, max_height, seed, octaves);
        self.valid
            && self.world_size == ws
            && self.max_height == mh
            && self.seed == s
            && self.octaves == oct
    }

    /// Copies cached data into `self` from `src` with zero heap allocations.
    pub fn copy_from(&mut self, src: &Self) {
        if self.heights.len() == src.heights.len() {
            self.heights.copy_from_slice(&src.heights);
            self.world_size = src.world_size;
            self.max_height = src.max_height;
            self.seed = src.seed;
            self.octaves = src.octaves;
            self.valid = src.valid;
        }
    }

    /// Rebuilds the 256x256 height grid only when terrain parameters changed (zero heap allocations).
    /// Returns `true` if a rebuild occurred, `false` if the existing cache was already valid.
    pub fn sync(
        &mut self,
        world_size: f32,
        max_height: f32,
        seed: u32,
        octaves: u32,
        pool: Option<&WorkerPool>,
    ) -> bool {
        let (ws, mh, s, oct) = sanitize_terrain_args(world_size, max_height, seed, octaves);
        if self.valid
            && self.world_size == ws
            && self.max_height == mh
            && self.seed == s
            && self.octaves == oct
        {
            return false;
        }

        let ctx = BakeCtx {
            heights: BakeRowPtr(self.heights.as_mut_ptr()),
            world_size: ws,
            max_height: mh,
            seed: s,
            octaves: oct,
        };

        if let Some(p) = pool {
            p.parallel_for_aligned(HEIGHTMAP_RES, 1, 64, &ctx, bake_rows_range);
        } else {
            bake_rows_range(&ctx, 0, HEIGHTMAP_RES);
        }

        self.world_size = ws;
        self.max_height = mh;
        self.seed = s;
        self.octaves = oct;
        self.valid = true;
        true
    }

    /// Fast O(1) bilinear height lookup against the L2-cached 256x256 grid.
    #[inline]
    pub fn sample_height(&self, x: f32, z: f32) -> f32 {
        if !self.valid || !x.is_finite() || !z.is_finite() {
            return 0.0;
        }

        let half = self.world_size * 0.5;
        let max_idx = (HEIGHTMAP_RES - 1) as f32;
        let inv_step = max_idx / self.world_size;

        let u = ((x + half) * inv_step).clamp(0.0, max_idx);
        let v = ((z + half) * inv_step).clamp(0.0, max_idx);

        let x0 = (u as usize).min(HEIGHTMAP_RES - 2);
        let z0 = (v as usize).min(HEIGHTMAP_RES - 2);
        let fx = u - (x0 as f32);
        let fz = v - (z0 as f32);

        let row0 = z0 * HEIGHTMAP_RES;
        let row1 = row0 + HEIGHTMAP_RES;

        let h00 = self.heights[row0 + x0];
        let h10 = self.heights[row0 + x0 + 1];
        let h01 = self.heights[row1 + x0];
        let h11 = self.heights[row1 + x0 + 1];

        let a = h00 + (h10 - h00) * fx;
        let b = h01 + (h11 - h01) * fx;
        a + (b - a) * fz
    }

    /// Fast O(1) bilinear height + central-difference normal lookup against the cached heightmap.
    #[inline]
    pub fn sample_height_and_normal(&self, x: f32, z: f32) -> (f32, [f32; 3]) {
        let h = self.sample_height(x, z);
        const EPS: f32 = 0.35;
        let h_l = self.sample_height(x - EPS, z);
        let h_r = self.sample_height(x + EPS, z);
        let h_d = self.sample_height(x, z - EPS);
        let h_u = self.sample_height(x, z + EPS);

        let nx = h_l - h_r;
        let ny = 2.0 * EPS;
        let nz = h_d - h_u;
        let len_sq = nx * nx + ny * ny + nz * nz;
        let normal = if len_sq > 1e-10 {
            let inv = 1.0 / len_sq.sqrt();
            [nx * inv, ny * inv, nz * inv]
        } else {
            [0.0, 1.0, 0.0]
        };
        (h, normal)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{DEFAULT_MAX_HEIGHT, DEFAULT_OCTAVES, DEFAULT_SEED, DEFAULT_WORLD_SIZE};

    #[test]
    fn heightmap_is_l2_sized_and_rebuilds_only_on_param_change() {
        let mut hm = IrigeHeightmap::new();
        assert_eq!(hm.byte_size(), 256 * 256 * 4);
        assert!(!hm.is_valid());

        assert!(hm.sync(DEFAULT_WORLD_SIZE, DEFAULT_MAX_HEIGHT, DEFAULT_SEED, DEFAULT_OCTAVES, None));
        assert!(hm.is_valid());
        assert!(hm.matches(DEFAULT_WORLD_SIZE, DEFAULT_MAX_HEIGHT, DEFAULT_SEED, DEFAULT_OCTAVES));

        // Redundant sync with identical parameters is a fast O(1) no-op
        assert!(!hm.sync(DEFAULT_WORLD_SIZE, DEFAULT_MAX_HEIGHT, DEFAULT_SEED, DEFAULT_OCTAVES, None));

        // Changing seed, max_height, world_size, or octaves triggers rebuild
        assert!(hm.sync(DEFAULT_WORLD_SIZE, DEFAULT_MAX_HEIGHT, DEFAULT_SEED + 1, DEFAULT_OCTAVES, None));
        assert!(hm.sync(DEFAULT_WORLD_SIZE, DEFAULT_MAX_HEIGHT + 4.0, DEFAULT_SEED + 1, DEFAULT_OCTAVES, None));
        assert!(hm.sync(DEFAULT_WORLD_SIZE + 20.0, DEFAULT_MAX_HEIGHT + 4.0, DEFAULT_SEED + 1, DEFAULT_OCTAVES, None));
        assert!(hm.sync(DEFAULT_WORLD_SIZE + 20.0, DEFAULT_MAX_HEIGHT + 4.0, DEFAULT_SEED + 1, DEFAULT_OCTAVES + 1, None));
    }

    #[test]
    fn heightmap_matches_analytic_terrain_on_grid_and_bilinear_interiors() {
        let pool = WorkerPool::new();
        let mut hm_seq = IrigeHeightmap::new();
        let mut hm_par = IrigeHeightmap::new();
        hm_seq.sync(DEFAULT_WORLD_SIZE, DEFAULT_MAX_HEIGHT, DEFAULT_SEED, DEFAULT_OCTAVES, None);
        hm_par.sync(DEFAULT_WORLD_SIZE, DEFAULT_MAX_HEIGHT, DEFAULT_SEED, DEFAULT_OCTAVES, Some(&pool));

        assert_eq!(hm_seq.heights, hm_par.heights);

        let step = DEFAULT_WORLD_SIZE / ((HEIGHTMAP_RES - 1) as f32);
        let half = DEFAULT_WORLD_SIZE * 0.5;

        // Exact match at grid nodes
        for gz in (0..HEIGHTMAP_RES).step_by(8) {
            for gx in (0..HEIGHTMAP_RES).step_by(8) {
                let x = -half + (gx as f32) * step;
                let z = -half + (gz as f32) * step;
                let cached = hm_par.sample_height(x, z);
                let analytic = sample_terrain_height_core(
                    x, z, DEFAULT_WORLD_SIZE, DEFAULT_MAX_HEIGHT, DEFAULT_SEED, DEFAULT_OCTAVES);
                assert!(
                    (cached - analytic).abs() < 1e-4,
                    "grid mismatch at ({x}, {z}): cached={cached} analytic={analytic}"
                );
            }
        }

        // Bounded bilinear error across arbitrary off-grid points
        let mut max_err = 0.0f32;
        for iz in -30..=30 {
            for ix in -30..=30 {
                let x = (ix as f32) * 5.31;
                let z = (iz as f32) * 5.17;
                let cached = hm_par.sample_height(x, z);
                let analytic = sample_terrain_height_core(
                    x, z, DEFAULT_WORLD_SIZE, DEFAULT_MAX_HEIGHT, DEFAULT_SEED, DEFAULT_OCTAVES);
                max_err = max_err.max((cached - analytic).abs());
            }
        }
        assert!(max_err < 0.75, "unexpected bilinear terrain error: {max_err}");

        let (h, n) = hm_par.sample_height_and_normal(0.0, 24.0);
        assert!(h.is_finite());
        let n_len = (n[0] * n[0] + n[1] * n[1] + n[2] * n[2]).sqrt();
        assert!((n_len - 1.0).abs() < 1e-4);
        assert!(n[1] > 0.0);
    }
}
