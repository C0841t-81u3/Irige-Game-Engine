//! Pre-allocated 2D Spatial Hash Grid storing static OBB colliders.

use super::{ObbCollider, MAX_COLLIDERS};
use crate::heightmap::IrigeHeightmap;

const GRID_DIM: usize = 64;
const GRID_MASK: i32 = (GRID_DIM as i32) - 1;
const GRID_BUCKETS: usize = GRID_DIM * GRID_DIM;
const CELL_SIZE: f32 = 8.0;
const MAX_GRID_ENTRIES: usize = 8192;
const MAX_CELLS_PER_COLLIDER: i32 = 25;

/// Pre-allocated fixed-capacity static OBB physics world and 2D Spatial Hash Grid.
pub struct IrigePhysicsWorld {
    pub(super) capacity: usize,
    pub(super) colliders: Vec<ObbCollider>,
    cell_heads: Vec<i32>,
    entries_col: Vec<u16>,
    entries_next: Vec<i32>,
    large_colliders: Vec<u16>,
    pub(super) heightmap: IrigeHeightmap,
}

impl IrigePhysicsWorld {
    pub(super) fn with_capacity(capacity: usize) -> Self {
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

    pub(super) fn clear(&mut self) {
        self.colliders.clear();
        self.cell_heads.fill(-1);
        self.entries_col.clear();
        self.entries_next.clear();
        self.large_colliders.clear();
    }

    pub(super) fn rebuild_grid(&mut self) {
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
    pub(super) fn visit_candidates<F: FnMut(&ObbCollider)>(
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
