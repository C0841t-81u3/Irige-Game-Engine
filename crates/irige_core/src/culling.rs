//! Frustum culling and contiguous GPU instance packing with zero heap allocations.

use crate::ecs::{IrigeEcsWorld, ENTITY_FLAG_ACTIVE, MAX_ENTITIES};
use crate::pool::CACHE_LINE_ENTITIES;

const MAX_BUCKETS: usize = 16;

/// Tightly packed 80-byte GPU per-instance payload matching GLSL `std430` layout.
#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct IrigeInstanceData {
    pub model: [f32; 16],
    pub color_roughness: [f32; 4],
}

/// Compact 48-byte raw entity descriptor uploaded to GPU compute culling SSBO.
#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct IrigeGpuRawInstance {
    pub pos_scale: [f32; 4],
    pub color_roughness: [f32; 4],
    pub yaw_mesh_radius_flags: [f32; 4],
}

/// Contiguous per-mesh instance slice produced by `irige_ecs_cull_and_pack`.
#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct IrigeDrawBucket {
    pub base_instance: u32,
    pub instance_count: u32,
}

const _: () = assert!(core::mem::size_of::<IrigeInstanceData>() == 80);
const _: () = assert!(core::mem::size_of::<IrigeGpuRawInstance>() == 48);
const _: () = assert!(core::mem::size_of::<IrigeDrawBucket>() == 8);

/// Clears output buckets and packs visible entities grouped by `mesh_id`.
///
/// # Safety
/// - `frustum_planes`, `out_instances`, and `out_buckets` must satisfy the same invariants as
///   `irige_ecs_cull_and_pack`.
pub(crate) unsafe fn cull_and_pack_world(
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
    if w.count == 0
        || out_buckets.is_null()
        || bucket_count == 0
        || out_instances.is_null()
        || out_capacity == 0
    {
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
            if !plane[0].is_finite()
                || !plane[1].is_finite()
                || !plane[2].is_finite()
                || !plane[3].is_finite()
            {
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
                        s * c,
                        0.0,
                        -s * sn,
                        0.0,
                        0.0,
                        s,
                        0.0,
                        0.0,
                        s * sn,
                        0.0,
                        s * c,
                        0.0,
                        w.pos_x[i],
                        w.pos_y[i],
                        w.pos_z[i],
                        1.0,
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

struct PtrMutRaw(*mut IrigeGpuRawInstance);
unsafe impl Send for PtrMutRaw {}
unsafe impl Sync for PtrMutRaw {}

struct RawPackCtx<'a> {
    world: &'a IrigeEcsWorld,
    out_ptr: PtrMutRaw,
}

fn pack_raw_chunk(ctx: &RawPackCtx<'_>, start: usize, end: usize) {
    let w = ctx.world;
    let chunk_len = end - start;
    // SAFETY: WorkerPool / caller guarantees `[start, end)` chunks are disjoint and within `capacity`.
    let out = unsafe { core::slice::from_raw_parts_mut(ctx.out_ptr.0.add(start), chunk_len) };
    for offset in 0..chunk_len {
        let i = start + offset;
        let sc = w.scale[i];
        out[offset] = IrigeGpuRawInstance {
            pos_scale: [w.pos_x[i], w.pos_y[i], w.pos_z[i], sc],
            color_roughness: [w.color_r[i], w.color_g[i], w.color_b[i], w.roughness[i]],
            yaw_mesh_radius_flags: [
                w.yaw[i],
                w.mesh_id[i] as f32,
                sc * 1.65,
                w.flags[i] as f32,
            ],
        };
    }
}

/// Packs active SoA entities into compact 48-byte `IrigeGpuRawInstance` entries in parallel
/// with zero heap allocations for GPU compute culling & LOD compaction.
///
/// # Safety
/// - `out_buf` must point to at least `capacity` writable `IrigeGpuRawInstance` elements.
pub(crate) unsafe fn pack_raw_instances_world(
    world: *const IrigeEcsWorld,
    out_buf: *mut IrigeGpuRawInstance,
    capacity: u32,
) -> u32 {
    let Some(w) = (unsafe { world.as_ref() }) else {
        return 0;
    };
    if w.count == 0 || out_buf.is_null() || capacity == 0 {
        return 0;
    }

    let n = w.count.min(capacity as usize).min(MAX_ENTITIES);
    let ctx = RawPackCtx {
        world: w,
        out_ptr: PtrMutRaw(out_buf),
    };

    if let Some(pool) = w.pool.as_ref() {
        pool.parallel_for_aligned(n, CACHE_LINE_ENTITIES, 2048, &ctx, pack_raw_chunk);
    } else {
        pack_raw_chunk(&ctx, 0, n);
    }

    n as u32
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{irige_ecs_create, irige_ecs_cull_and_pack, irige_ecs_destroy};

    #[test]
    fn ecs_cull_and_pack_groups_buckets_and_culls_behind_camera() {
        let world = irige_ecs_create(64);
        unsafe {
            let w = &mut *world;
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
                1.0, 0.0, 0.0, 50.0,
                -1.0, 0.0, 0.0, 50.0,
                0.0, 1.0, 0.0, 50.0,
                0.0, -1.0, 0.0, 50.0,
                0.0, 0.0, 1.0, -1.0,
                0.0, 0.0, -1.0, 100.0,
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

            assert!((out[0].model[12] - 2.0).abs() < 1e-6);
            assert!((out[1].model[12] - 0.0).abs() < 1e-6);
            assert!((out[2].model[12] - (-3.0)).abs() < 1e-6);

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

    #[test]
    fn ecs_50k_spawn_step_and_pack_raw_instances() {
        use crate::{
            irige_ecs_capacity, irige_ecs_pack_raw_instances, irige_ecs_spawn_grid, irige_ecs_step,
        };
        assert_eq!(core::mem::size_of::<IrigeGpuRawInstance>(), 48);
        assert_eq!(MAX_ENTITIES, 65_536);

        let world = irige_ecs_create(0);
        assert!(!world.is_null());
        unsafe {
            assert_eq!(irige_ecs_capacity(world), 65_536);
            let spawned = irige_ecs_spawn_grid(world, 50_000, 128.0, 12.0, 42, 4, 2026);
            assert_eq!(spawned, 50_000);
            irige_ecs_step(world, 1.0 / 60.0, 60.0, 1.0, 128.0, 12.0, 42);

            let mut raw = vec![IrigeGpuRawInstance::default(); 50_000];
            let packed = irige_ecs_pack_raw_instances(world, raw.as_mut_ptr(), 50_000);
            assert_eq!(packed, 50_000);

            let mut mesh_seen = [0u32; 3];
            for r in &raw {
                assert!(r.pos_scale[3] > 0.0);
                assert!((r.yaw_mesh_radius_flags[2] - r.pos_scale[3] * 1.65).abs() < 1e-5);
                let mesh_id = r.yaw_mesh_radius_flags[1] as usize;
                assert!(mesh_id < 3);
                mesh_seen[mesh_id] += 1;
                assert_eq!(r.yaw_mesh_radius_flags[3] as u32, ENTITY_FLAG_ACTIVE);
            }
            assert!(mesh_seen[0] > 0 && mesh_seen[1] > 0 && mesh_seen[2] > 0);
            assert_eq!(
                irige_ecs_pack_raw_instances(core::ptr::null(), raw.as_mut_ptr(), 50_000),
                0
            );
            irige_ecs_destroy(world);
        }
    }
}
