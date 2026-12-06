//! Unit tests for Spatial-Hash collision grid, CharacterBody3D, and spring-arm raycasts.

use super::character::step_character_internal;
use super::collision::sample_terrain_height_and_normal;
use super::*;
use crate::sample_terrain_height_core;

#[test]
fn spatial_hash_insertion_query_and_clear_zero_overflow() {
    let pw = irige_physics_create(0);
    assert!(!pw.is_null());
    unsafe {
        assert_eq!(irige_physics_collider_count(pw), 0);

        let ident = [1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0];
        let c1 = [2.0, 5.0, 3.0];
        let h1 = [1.5, 4.0, 1.5];
        assert_eq!(
            irige_physics_add_obb_collider(pw, c1.as_ptr(), h1.as_ptr(), ident.as_ptr()),
            1
        );

        let c2 = [120.0, 5.0, -95.0];
        let h2 = [2.0, 4.0, 2.0];
        assert_eq!(
            irige_physics_add_obb_collider(pw, c2.as_ptr(), h2.as_ptr(), ident.as_ptr()),
            1
        );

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
        assert_eq!(
            irige_physics_add_obb_collider(pw, center.as_ptr(), half.as_ptr(), ident.as_ptr()),
            1
        );
        irige_physics_rebuild_grid(pw);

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
        assert_eq!(
            irige_physics_add_obb_collider(
                pw,
                pillar_c.as_ptr(),
                pillar_h.as_ptr(),
                ident.as_ptr()
            ),
            1
        );
        irige_physics_rebuild_grid(pw);

        let origin = [0.0f32, ground_y + 1.5, 24.0f32];
        let back_dir = [0.0f32, 0.0, 1.0f32];
        let obstructed = irige_physics_raycast_spring_arm(
            pw,
            origin.as_ptr(),
            back_dir.as_ptr(),
            8.0,
            0.25,
            360.0,
            48.0,
            1337,
            4,
        );
        assert!(obstructed < 3.0 && obstructed >= 0.35);

        let clear_dir = [0.0f32, 0.3, -1.0f32];
        let clear = irige_physics_raycast_spring_arm(
            pw,
            origin.as_ptr(),
            clear_dir.as_ptr(),
            8.0,
            0.25,
            360.0,
            48.0,
            1337,
            4,
        );
        assert!((clear - 8.0).abs() < 1e-4);

        let down_dir = [0.0f32, -0.9, 0.2f32];
        let terr_hit = irige_physics_raycast_spring_arm(
            core::ptr::null(),
            origin.as_ptr(),
            down_dir.as_ptr(),
            8.0,
            0.25,
            360.0,
            48.0,
            1337,
            4,
        );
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
            pw,
            origin.as_ptr(),
            down_dir.as_ptr(),
            8.0,
            0.25,
            360.0,
            48.0,
            1337,
            4,
        );
        assert!(hit < 1.5 && hit >= 0.35);

        irige_physics_destroy(pw);
    }
}
