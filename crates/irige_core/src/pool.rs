//! Pre-allocated, zero-per-frame-allocation Rust Worker Thread Pool for Irige core systems.

use std::sync::{Arc, Condvar, Mutex};
use std::thread::{self, JoinHandle};

/// Maximum total worker+caller threads used per job dispatch.
pub const MAX_POOL_THREADS: usize = 8;

/// Cache-line-aligned entity chunk granularity (64 floats = 256 bytes, avoiding false sharing).
pub const CACHE_LINE_ENTITIES: usize = 64;

type JobTrampoline = unsafe fn(*const u8, usize, usize);

#[derive(Clone, Copy)]
struct JobDesc {
    func: JobTrampoline,
    ctx: *const u8,
    ranges: [(usize, usize); MAX_POOL_THREADS],
}

unsafe fn noop_job(_ctx: *const u8, _start: usize, _end: usize) {}

impl JobDesc {
    const fn empty() -> Self {
        Self {
            func: noop_job,
            ctx: core::ptr::null(),
            ranges: [(0, 0); MAX_POOL_THREADS],
        }
    }
}

// SAFETY: `JobDesc` is dispatched strictly within the lifetime of `parallel_for_aligned`,
// which blocks on `done_cv` until every worker finishes reading `ctx` and disjoint ranges.
unsafe impl Send for JobDesc {}
unsafe impl Sync for JobDesc {}

struct PoolControl {
    generation: u64,
    shutdown: bool,
    remaining_workers: usize,
    job: JobDesc,
}

struct SharedPoolState {
    mutex: Mutex<PoolControl>,
    work_cv: Condvar,
    done_cv: Condvar,
}

/// Lightweight persistent worker pool with pre-allocated synchronization and zero per-dispatch heap allocations.
pub struct WorkerPool {
    state: Arc<SharedPoolState>,
    handles: Vec<JoinHandle<()>>,
    total_threads: usize,
}

impl WorkerPool {
    /// Spawns a fixed, capped pool of worker threads once at world creation.
    pub fn new() -> Self {
        let hw = thread::available_parallelism()
            .map(core::num::NonZeroUsize::get)
            .unwrap_or(4);
        let desired_total = hw.clamp(1, MAX_POOL_THREADS);
        let max_workers = desired_total.saturating_sub(1);

        let state = Arc::new(SharedPoolState {
            mutex: Mutex::new(PoolControl {
                generation: 0,
                shutdown: false,
                remaining_workers: 0,
                job: JobDesc::empty(),
            }),
            work_cv: Condvar::new(),
            done_cv: Condvar::new(),
        });

        let mut handles = Vec::with_capacity(max_workers);
        for i in 0..max_workers {
            let worker_slot = handles.len() + 1;
            let shared = Arc::clone(&state);
            if let Ok(handle) = thread::Builder::new()
                .name(format!("irige-worker-{}", i + 1))
                .spawn(move || worker_loop(shared, worker_slot))
            {
                handles.push(handle);
            }
        }

        let total_threads = handles.len() + 1;
        Self {
            state,
            handles,
            total_threads,
        }
    }

    #[cfg(test)]
    #[inline]
    pub fn thread_count(&self) -> usize {
        self.total_threads
    }

    /// Splits `[0, len)` into cache-aligned disjoint chunks across the calling thread and pre-spawned workers.
    /// Performs zero heap allocations per invocation.
    pub fn parallel_for_aligned<C: Sync>(
        &self,
        len: usize,
        chunk_align: usize,
        min_parallel_len: usize,
        ctx: &C,
        func: fn(&C, usize, usize),
    ) {
        if len == 0 {
            return;
        }

        let num_workers = self.handles.len();
        if num_workers == 0 || len < min_parallel_len {
            func(ctx, 0, len);
            return;
        }

        let align = chunk_align.max(1);
        let t_count = self.total_threads.min(MAX_POOL_THREADS);
        let raw_chunk = len.div_ceil(t_count);
        let aligned_chunk = raw_chunk.div_ceil(align) * align;

        let mut ranges = [(0usize, 0usize); MAX_POOL_THREADS];
        let mut cursor = 0usize;
        for slot in ranges.iter_mut().take(t_count) {
            let start = cursor.min(len);
            let end = start.saturating_add(aligned_chunk).min(len);
            *slot = (start, end);
            cursor = end;
        }

        // If only chunk 0 has work after alignment, execute inline without waking workers
        if ranges[0].1 >= len {
            func(ctx, 0, len);
            return;
        }

        struct DispatchPacket<'a, T> {
            ctx: &'a T,
            func: fn(&T, usize, usize),
        }

        unsafe fn trampoline<T>(raw: *const u8, start: usize, end: usize) {
            // SAFETY: `raw` points to a valid `DispatchPacket<T>` on the caller's stack for
            // the entire duration until `done_cv` confirms all workers finished.
            let pkt = unsafe { &*(raw as *const DispatchPacket<'_, T>) };
            (pkt.func)(pkt.ctx, start, end);
        }

        let packet = DispatchPacket { ctx, func };
        let packet_ptr = core::ptr::addr_of!(packet).cast::<u8>();

        {
            let mut guard = self.state.mutex.lock().unwrap_or_else(|e| e.into_inner());
            guard.job = JobDesc {
                func: trampoline::<C>,
                ctx: packet_ptr,
                ranges,
            };
            guard.remaining_workers = num_workers;
            guard.generation = guard.generation.wrapping_add(1);
            self.state.work_cv.notify_all();
        }

        // Calling thread executes chunk 0 in parallel with worker threads 1..=num_workers
        let (c0_start, c0_end) = ranges[0];
        if c0_start < c0_end {
            func(ctx, c0_start, c0_end);
        }

        let mut guard = self.state.mutex.lock().unwrap_or_else(|e| e.into_inner());
        while guard.remaining_workers > 0 {
            guard = self
                .state
                .done_cv
                .wait(guard)
                .unwrap_or_else(|e| e.into_inner());
        }
        guard.job = JobDesc::empty();
    }
}

impl Drop for WorkerPool {
    fn drop(&mut self) {
        {
            let mut guard = self.state.mutex.lock().unwrap_or_else(|e| e.into_inner());
            guard.shutdown = true;
            self.state.work_cv.notify_all();
        }
        for handle in self.handles.drain(..) {
            let _ = handle.join();
        }
    }
}

fn worker_loop(shared: Arc<SharedPoolState>, worker_slot: usize) {
    let mut seen_gen = 0u64;
    let mut guard = shared.mutex.lock().unwrap_or_else(|e| e.into_inner());
    loop {
        while !guard.shutdown && guard.generation == seen_gen {
            guard = shared
                .work_cv
                .wait(guard)
                .unwrap_or_else(|e| e.into_inner());
        }
        if guard.shutdown {
            break;
        }
        seen_gen = guard.generation;
        let job = guard.job;
        drop(guard);

        let (start, end) = job.ranges[worker_slot];
        if start < end {
            // SAFETY: Caller pinned `job.ctx` and guarantees disjoint `[start, end)` access until
            // `remaining_workers` reaches zero.
            unsafe { (job.func)(job.ctx, start, end) };
        }

        guard = shared.mutex.lock().unwrap_or_else(|e| e.into_inner());
        guard.remaining_workers = guard.remaining_workers.saturating_sub(1);
        if guard.remaining_workers == 0 {
            shared.done_cv.notify_one();
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use core::cell::UnsafeCell;

    struct SliceWriteCtx(*mut u32);
    unsafe impl Send for SliceWriteCtx {}
    unsafe impl Sync for SliceWriteCtx {}

    #[test]
    fn worker_pool_covers_every_index_once_with_aligned_chunks() {
        let pool = WorkerPool::new();
        assert!(pool.thread_count() >= 1 && pool.thread_count() <= MAX_POOL_THREADS);

        for len in [0usize, 1, 63, 64, 511, 512, 1025, 10_000, 16_384] {
            let mut data = vec![0u32; len];
            let ctx = SliceWriteCtx(data.as_mut_ptr());
            pool.parallel_for_aligned(len, CACHE_LINE_ENTITIES, 512, &ctx, |c, start, end| {
                // SAFETY: `[start, end)` ranges are strictly disjoint across worker threads.
                let slice = unsafe { core::slice::from_raw_parts_mut(c.0.add(start), end - start) };
                for (local_idx, slot) in slice.iter_mut().enumerate() {
                    *slot = (start + local_idx) as u32 + 1;
                }
            });
            for (idx, &val) in data.iter().enumerate() {
                assert_eq!(val, idx as u32 + 1, "mismatch at index {idx} for len={len}");
            }
        }
        let _unused = UnsafeCell::new(0u8);
    }
}
