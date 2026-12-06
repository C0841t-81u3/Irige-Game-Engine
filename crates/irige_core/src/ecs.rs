//! Pre-allocated Structure-of-Arrays (SoA) ECS world and deterministic parallel step kernel.

use crate::heightmap::IrigeHeightmap;
use crate::pool::{WorkerPool, CACHE_LINE_ENTITIES};
use crate::{
    irige_hash_u64, sanitize_terrain_args, DEFAULT_OCTAVES, IRIGE_ECS_MAX_ENTITIES,
    IRIGE_ECS_MESH_COUNT,
};

pub(crate) const MAX_ENTITIES: usize = IRIGE_ECS_MAX_ENTITIES as usize;
pub(crate) const ENTITY_FLAG_ACTIVE: u32 = 1;

const _: () = assert!(MAX_ENTITIES % 64 == 0);

#[inline]
fn hash_to_unit_f32(hash: u64) -> f32 {
    ((hash >> 40) as u32) as f32 / 16_777_216.0f32
}

/// Pre-allocated Structure-of-Arrays (SoA) ECS world with zero per-frame heap allocations.
pub struct IrigeEcsWorld {
    pub(crate) capacity: usize,
    pub(crate) count: usize,
    pub(crate) terrain_octaves: u32,
    pub(crate) pos_x: Vec<f32>,
    pub(crate) pos_y: Vec<f32>,
    pub(crate) pos_z: Vec<f32>,
    pub(crate) vel_x: Vec<f32>,
    pub(crate) vel_z: Vec<f32>,
    pub(crate) yaw: Vec<f32>,
    pub(crate) scale: Vec<f32>,
    pub(crate) color_r: Vec<f32>,
    pub(crate) color_g: Vec<f32>,
    pub(crate) color_b: Vec<f32>,
    pub(crate) roughness: Vec<f32>,
    pub(crate) mesh_id: Vec<u32>,
    pub(crate) flags: Vec<u32>,
    pub(crate) heightmap: IrigeHeightmap,
    pub(crate) pool: Option<WorkerPool>,
}

impl IrigeEcsWorld {
    pub(crate) fn with_capacity(capacity: usize) -> Self {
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

    pub(crate) fn ensure_pool(&mut self) {
        if self.pool.is_none() {
            self.pool = Some(WorkerPool::new());
        }
    }

    pub(crate) fn clear(&mut self) {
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

    pub(crate) fn copy_from_world(&mut self, src: &Self) {
        self.clear();
        let n = src.count.min(self.capacity);
        self.count = n;
        self.terrain_octaves = src.terrain_octaves;
        self.pos_x.extend_from_slice(&src.pos_x[..n]);
        self.pos_y.extend_from_slice(&src.pos_y[..n]);
        self.pos_z.extend_from_slice(&src.pos_z[..n]);
        self.vel_x.extend_from_slice(&src.vel_x[..n]);
        self.vel_z.extend_from_slice(&src.vel_z[..n]);
        self.yaw.extend_from_slice(&src.yaw[..n]);
        self.scale.extend_from_slice(&src.scale[..n]);
        self.color_r.extend_from_slice(&src.color_r[..n]);
        self.color_g.extend_from_slice(&src.color_g[..n]);
        self.color_b.extend_from_slice(&src.color_b[..n]);
        self.roughness.extend_from_slice(&src.roughness[..n]);
        self.mesh_id.extend_from_slice(&src.mesh_id[..n]);
        self.flags.extend_from_slice(&src.flags[..n]);
        self.heightmap.copy_from(&src.heightmap);
    }

    pub(crate) fn spawn_grid(
        &mut self,
        target_count: u32,
        terrain_world_size: f32,
        terrain_max_height: f32,
        terrain_seed: u32,
        terrain_octaves: u32,
        spawn_seed: u32,
    ) -> u32 {
        self.clear();
        let (ws, mh, tseed, oct) = sanitize_terrain_args(
            terrain_world_size,
            terrain_max_height,
            terrain_seed,
            terrain_octaves,
        );
        self.terrain_octaves = oct;

        let count = (target_count as usize).min(self.capacity);
        if count >= 512 {
            self.ensure_pool();
        }
        self.heightmap.sync(ws, mh, tseed, oct, self.pool.as_ref());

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
            let py = self.heightmap.sample_height(px, pz);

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

            self.pos_x.push(px);
            self.pos_y.push(py);
            self.pos_z.push(pz);
            self.vel_x.push(vx);
            self.vel_z.push(vz);
            self.yaw.push(vx.atan2(vz));
            self.scale.push(sc);
            self.color_r.push((pal[0] * tint_var).clamp(0.03, 0.96));
            self.color_g.push((pal[1] * tint_var).clamp(0.03, 0.96));
            self.color_b.push((pal[2] * tint_var).clamp(0.03, 0.96));
            self.roughness.push(rough);
            self.mesh_id.push(mesh);
            self.flags.push(ENTITY_FLAG_ACTIVE);
        }

        self.count = count;
        count as u32
    }

    pub(crate) fn sync_heightmap(
        &mut self,
        terrain_world_size: f32,
        terrain_max_height: f32,
        terrain_seed: u32,
        terrain_octaves: u32,
    ) {
        let (ws, mh, tseed, oct) = sanitize_terrain_args(
            terrain_world_size,
            terrain_max_height,
            terrain_seed,
            terrain_octaves,
        );
        self.terrain_octaves = oct;
        if self.capacity >= 512 {
            self.ensure_pool();
        }
        self.heightmap.sync(ws, mh, tseed, oct, self.pool.as_ref());
    }

    pub(crate) fn step(
        &mut self,
        dt: f32,
        half_extent: f32,
        sim_speed: f32,
        terrain_world_size: f32,
        terrain_max_height: f32,
        terrain_seed: u32,
    ) {
        if self.count == 0 {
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
            self.terrain_octaves,
        );
        let bound = if half_extent.is_finite() && half_extent > 4.0 {
            half_extent.min(ws * 0.48)
        } else {
            ws * 0.45
        };

        let n = self.count;
        if n >= 512 {
            self.ensure_pool();
        }
        self.heightmap.sync(ws, mh, tseed, oct, self.pool.as_ref());

        let ctx = EcsStepCtx {
            pos_x: PtrMutF32(self.pos_x.as_mut_ptr()),
            pos_y: PtrMutF32(self.pos_y.as_mut_ptr()),
            pos_z: PtrMutF32(self.pos_z.as_mut_ptr()),
            vel_x: PtrMutF32(self.vel_x.as_mut_ptr()),
            vel_z: PtrMutF32(self.vel_z.as_mut_ptr()),
            yaw: PtrMutF32(self.yaw.as_mut_ptr()),
            flags: &self.flags[..n],
            heightmap: &self.heightmap,
            step_dt,
            bound,
        };

        if let Some(pool) = self.pool.as_ref() {
            pool.parallel_for_aligned(n, CACHE_LINE_ENTITIES, 512, &ctx, step_ecs_chunk);
        } else {
            step_ecs_chunk(&ctx, 0, n);
        }
    }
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

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{
        irige_ecs_copy, irige_ecs_create, irige_ecs_destroy, irige_ecs_spawn_grid, irige_ecs_step,
        irige_terrain_sample_height, IrigeTerrainParams, DEFAULT_SEED,
    };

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
}
