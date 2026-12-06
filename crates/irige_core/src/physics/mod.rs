//! Spatial-Hash static OBB collision grid, CharacterBody3D move-and-slide controller,
//! and collision-aware spring-arm raycasting for Irige Game Engine.

mod character;
mod collision;
mod ffi_physics;
mod spatial_grid;
#[cfg(test)]
mod tests;

pub use ffi_physics::*;
pub use spatial_grid::IrigePhysicsWorld;

use crate::DEFAULT_OCTAVES;

/// Fixed upper bound on static OBB colliders (`IRIGE_PHYSICS_MAX_COLLIDERS`).
pub const IRIGE_PHYSICS_MAX_COLLIDERS: u32 = 1024;

pub(super) const MAX_COLLIDERS: usize = IRIGE_PHYSICS_MAX_COLLIDERS as usize;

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
pub(super) struct ObbCollider {
    pub(super) center: [f32; 3],
    pub(super) half: [f32; 3],
    pub(super) axes: [[f32; 3]; 3],
    pub(super) min_xz: [f32; 2],
    pub(super) max_xz: [f32; 2],
}
