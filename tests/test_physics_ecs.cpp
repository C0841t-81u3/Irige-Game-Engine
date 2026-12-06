#include "tests/test_harness.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <vector>
#include <glm/glm.hpp>

#include "core/profiler.hpp"
#include "irige/c_api.h"
#include "scene/camera.hpp"
#include "scene/picking.hpp"
#include "scene/scene.hpp"

namespace irige::tests {

int test_ecs_10k_cull_and_pack() {
    IrigeEcsWorld* world = irige_ecs_create(IRIGE_ECS_MAX_ENTITIES);
    IRIGE_CHECK(world != nullptr);
    IRIGE_CHECK(irige_ecs_capacity(world) == IRIGE_ECS_MAX_ENTITIES);

    const std::uint32_t spawned = irige_ecs_spawn_grid(world, 10000u, 360.0f, 48.0f, 1337u, 4u, 2026u);
    IRIGE_CHECK(spawned == 10000u);
    IRIGE_CHECK(irige_ecs_count(world) == 10000u);

    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 10; ++i) {
        irige_ecs_step(world, 1.0f / 60.0f, 160.0f, 1.0f, 360.0f, 48.0f, 1337u);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double avg_step_ms =
        std::chrono::duration<double, std::milli>(t1 - t0).count() / 10.0;

    std::vector<IrigeInstanceData> staging(10000u);
    std::array<IrigeDrawBucket, IRIGE_ECS_MESH_COUNT> buckets{};

    const std::uint32_t unculled = irige_ecs_cull_and_pack(
        world,
        nullptr,
        0u,
        staging.data(),
        static_cast<std::uint32_t>(staging.size()),
        buckets.data(),
        static_cast<std::uint32_t>(buckets.size()));
    IRIGE_CHECK(unculled == 10000u);
    IRIGE_CHECK(buckets[0].base_instance == 0u);
    IRIGE_CHECK(buckets[1].base_instance == buckets[0].instance_count);
    IRIGE_CHECK(buckets[2].base_instance == buckets[0].instance_count + buckets[1].instance_count);
    IRIGE_CHECK(buckets[0].instance_count + buckets[1].instance_count + buckets[2].instance_count == 10000u);
    IRIGE_CHECK(buckets[0].instance_count > 2000u);
    IRIGE_CHECK(buckets[1].instance_count > 2000u);
    IRIGE_CHECK(buckets[2].instance_count > 2000u);

    irige::scene::Camera cam;
    const glm::mat4 vp = cam.projection_matrix(16.0f / 9.0f) * cam.view_matrix();
    const glm::vec4 row0{vp[0][0], vp[1][0], vp[2][0], vp[3][0]};
    const glm::vec4 row1{vp[0][1], vp[1][1], vp[2][1], vp[3][1]};
    const glm::vec4 row2{vp[0][2], vp[1][2], vp[2][2], vp[3][2]};
    const glm::vec4 row3{vp[0][3], vp[1][3], vp[2][3], vp[3][3]};
    const glm::vec4 raw[6] = {
        row3 + row0, row3 - row0, row3 + row1, row3 - row1, row3 + row2, row3 - row2,
    };
    float planes[24]{};
    for (int i = 0; i < 6; ++i) {
        const glm::vec4 norm = raw[i] / glm::length(glm::vec3(raw[i]));
        planes[i * 4 + 0] = norm.x;
        planes[i * 4 + 1] = norm.y;
        planes[i * 4 + 2] = norm.z;
        planes[i * 4 + 3] = norm.w;
    }

    const std::uint32_t culled = irige_ecs_cull_and_pack(
        world,
        planes,
        1u,
        staging.data(),
        static_cast<std::uint32_t>(staging.size()),
        buckets.data(),
        static_cast<std::uint32_t>(buckets.size()));
    IRIGE_CHECK(culled > 0u && culled < 10000u);
    IRIGE_CHECK(buckets[0].instance_count + buckets[1].instance_count + buckets[2].instance_count == culled);

    cam.position = glm::vec3{0.0f, 500.0f, 0.0f};
    cam.pitch_deg = 85.0f;
    const glm::mat4 sky_vp = cam.projection_matrix(1.0f) * cam.view_matrix();
    const glm::vec4 srow0{sky_vp[0][0], sky_vp[1][0], sky_vp[2][0], sky_vp[3][0]};
    const glm::vec4 srow1{sky_vp[0][1], sky_vp[1][1], sky_vp[2][1], sky_vp[3][1]};
    const glm::vec4 srow2{sky_vp[0][2], sky_vp[1][2], sky_vp[2][2], sky_vp[3][2]};
    const glm::vec4 srow3{sky_vp[0][3], sky_vp[1][3], sky_vp[2][3], sky_vp[3][3]};
    const glm::vec4 sraw[6] = {
        srow3 + srow0, srow3 - srow0, srow3 + srow1, srow3 - srow1, srow3 + srow2, srow3 - srow2,
    };
    for (int i = 0; i < 6; ++i) {
        const glm::vec4 norm = sraw[i] / glm::length(glm::vec3(sraw[i]));
        planes[i * 4 + 0] = norm.x;
        planes[i * 4 + 1] = norm.y;
        planes[i * 4 + 2] = norm.z;
        planes[i * 4 + 3] = norm.w;
    }
    const std::uint32_t sky_vis = irige_ecs_cull_and_pack(
        world,
        planes,
        1u,
        staging.data(),
        static_cast<std::uint32_t>(staging.size()),
        buckets.data(),
        static_cast<std::uint32_t>(buckets.size()));
    IRIGE_CHECK(sky_vis == 0u);

    irige_ecs_destroy(world);
    std::cout << "[PASS] test_ecs_10k_cull_and_pack (10K step avg: " << avg_step_ms << " ms)\n";
    return 0;
}

int test_physics_spatial_hash_and_character() {
    IrigePhysicsWorld* world = irige_physics_create(0u);
    IRIGE_CHECK(world != nullptr);
    IRIGE_CHECK(irige_physics_collider_count(world) == 0u);

    const IrigeTerrainParams tparams{360.0f, 48.0f, 1337u, 4u};
    const float pillar_h = irige_terrain_sample_height(0.0f, 24.0f, &tparams);
    const float obb_center[3]{0.0f, pillar_h + 5.0f, 24.0f};
    const float obb_half[3]{1.5f, 5.0f, 1.5f};
    const float obb_basis[9]{
        1.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 1.0f,
    };
    IRIGE_CHECK(irige_physics_add_obb_collider(world, obb_center, obb_half, obb_basis) == 1);
    irige_physics_rebuild_grid(world);
    IRIGE_CHECK(irige_physics_collider_count(world) == 1u);

    const float start_ground = irige_terrain_sample_height(0.0f, 32.0f, &tparams);
    IrigeCharacterState ch{};
    ch.position[0] = 0.0f;
    ch.position[1] = start_ground + 3.0f;
    ch.position[2] = 32.0f;
    ch.floor_normal[1] = 1.0f;

    IrigeCharacterInput in{};
    in.dt = 1.0f / 60.0f;
    in.move_speed = 7.0f;
    in.sprint_speed = 12.0f;
    in.jump_velocity = 8.5f;
    in.gravity = 22.0f;
    in.max_slope_deg = 45.0f;
    in.capsule_radius = 0.42f;
    in.capsule_height = 1.80f;
    in.terrain_world_size = tparams.world_size;
    in.terrain_max_height = tparams.max_height;
    in.terrain_seed = tparams.seed;
    in.terrain_octaves = tparams.octaves;

    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    for (int i = 0; i < 120; ++i) {
        irige_physics_step_character(world, &in, &ch);
    }
    g_track_allocs.store(false, std::memory_order_relaxed);
    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
    IRIGE_CHECK(ch.is_grounded == 1u);
    IRIGE_CHECK(std::abs(ch.position[1] - start_ground) < 0.05f);

    in.jump_pressed = 1u;
    irige_physics_step_character(world, &in, &ch);
    IRIGE_CHECK(ch.velocity[1] > 5.0f);
    IRIGE_CHECK(ch.is_grounded == 0u);
    in.jump_pressed = 0u;
    for (int i = 0; i < 80; ++i) {
        irige_physics_step_character(world, &in, &ch);
    }
    IRIGE_CHECK(ch.is_grounded == 1u);

    in.move_dir_xz[0] = 0.0f;
    in.move_dir_xz[1] = -1.0f;
    in.sprint = 1u;
    for (int i = 0; i < 90; ++i) {
        irige_physics_step_character(world, &in, &ch);
    }
    IRIGE_CHECK(ch.position[2] < 29.0f);
    IRIGE_CHECK(ch.position[2] >= 25.80f);

    in.move_dir_xz[0] = 0.7071f;
    in.move_dir_xz[1] = -0.7071f;
    for (int i = 0; i < 30; ++i) {
        irige_physics_step_character(world, &in, &ch);
    }
    IRIGE_CHECK(ch.position[0] > 0.25f);

    const float ray_origin[3]{0.0f, pillar_h + 2.0f, 28.0f};
    const float ray_dir[3]{0.0f, 0.0f, -1.0f};
    const float clamped_arm = irige_physics_raycast_spring_arm(
        world, ray_origin, ray_dir, 10.0f, 0.25f,
        tparams.world_size, tparams.max_height, tparams.seed, tparams.octaves);
    IRIGE_CHECK(clamped_arm > 1.5f && clamped_arm < 2.6f);

    irige_physics_sync_heightmap(world, tparams.world_size, tparams.max_height, tparams.seed, tparams.octaves);
    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    for (int i = 0; i < 30; ++i) {
        irige_physics_step_character(world, &in, &ch);
    }
    g_track_allocs.store(false, std::memory_order_relaxed);
    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
    const float cached_arm = irige_physics_raycast_spring_arm(
        world, ray_origin, ray_dir, 10.0f, 0.25f,
        tparams.world_size, tparams.max_height, tparams.seed, tparams.octaves);
    IRIGE_CHECK(cached_arm > 1.5f && cached_arm < 2.6f);

    irige_physics_destroy(world);
    std::cout << "[PASS] test_physics_spatial_hash_and_character\n";
    return 0;
}

int test_frame_profiler_and_heightmap_ffi() {
    irige::core::FrameProfiler profiler;
    IRIGE_CHECK(profiler.frame_count() == 0);

    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    for (int f = 0; f < 5; ++f) {
        profiler.begin_frame();
        {
            irige::core::ScopedProfilePass ecs_scope(&profiler, irige::core::ProfilePass::EcsStep);
            profiler.add_sample(irige::core::ProfilePass::CullAndPack, 0.25);
            profiler.add_sample(irige::core::ProfilePass::CullAndPack, 0.35);
            profiler.add_sample(irige::core::ProfilePass::ShadowPass, 1.5);
            profiler.add_sample(irige::core::ProfilePass::ColorPass, 2.2);
            profiler.add_sample(irige::core::ProfilePass::ColorPass, -5.0);
            profiler.add_sample(irige::core::ProfilePass::Physics, std::numeric_limits<double>::quiet_NaN());
        }
        profiler.end_frame();
    }
    g_track_allocs.store(false, std::memory_order_relaxed);
    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
    IRIGE_CHECK(profiler.frame_count() == 5u);
    IRIGE_CHECK(std::abs(profiler.stats(irige::core::ProfilePass::CullAndPack).raw_ms - 0.60) < 1e-6);
    IRIGE_CHECK(std::abs(profiler.stats(irige::core::ProfilePass::ShadowPass).smoothed_ms - 1.5) < 1e-6);
    IRIGE_CHECK(std::abs(profiler.stats(irige::core::ProfilePass::ColorPass).peak_ms - 2.2) < 1e-6);
    IRIGE_CHECK(profiler.stats(irige::core::ProfilePass::Physics).raw_ms == 0.0);

    profiler.reset();
    IRIGE_CHECK(profiler.frame_count() == 0u);
    IRIGE_CHECK(profiler.stats(irige::core::ProfilePass::ShadowPass).peak_ms == 0.0);

    irige_ecs_sync_heightmap(nullptr, 360.0f, 48.0f, 1337u, 4u);
    irige_physics_sync_heightmap(nullptr, 360.0f, 48.0f, 1337u, 4u);

    IrigeEcsWorld* ecs = irige_ecs_create(64u);
    IrigePhysicsWorld* phys = irige_physics_create(16u);
    IRIGE_CHECK(ecs != nullptr && phys != nullptr);
    irige_ecs_spawn_grid(ecs, 32u, 360.0f, 48.0f, 1337u, 4u, 7u);

    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    irige_ecs_sync_heightmap(ecs, 360.0f, 48.0f, 1337u, 4u);
    irige_physics_sync_heightmap(phys, 360.0f, 48.0f, 1337u, 4u);
    irige_ecs_step(ecs, 1.0f / 60.0f, 150.0f, 1.0f, 360.0f, 48.0f, 1337u);
    g_track_allocs.store(false, std::memory_order_relaxed);
    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);

    irige_physics_destroy(phys);
    irige_ecs_destroy(ecs);
    std::cout << "[PASS] test_frame_profiler_and_heightmap_ffi\n";
    return 0;
}

int test_viewport_picking() {
    irige::scene::Scene scene;
    scene.reset_default(irige::rhi::QualityPreset::Low);
    auto* pillar = scene.find_node(scene.sample_pillar_node_id());
    IRIGE_CHECK(pillar != nullptr);
    pillar->transform.position = glm::vec3{0.0f, 0.0f, -20.0f};
    pillar->transform.scale = glm::vec3{1.0f, 1.0f, 1.0f};

    struct TestBoundsCtx {
        irige::scene::NodeId pillar_id{0};
    } bounds_ctx{pillar->id};

    auto lookup_cb = [](const irige::scene::SceneNode& node, void* ctx) noexcept -> irige::scene::LocalBounds {
        const auto* c = static_cast<const TestBoundsCtx*>(ctx);
        if (node.id == c->pillar_id) {
            return irige::scene::LocalBounds{
                glm::vec3{-0.7f, 0.0f, -0.7f},
                glm::vec3{0.7f, 3.2f, 0.7f},
                true,
            };
        }
        return irige::scene::LocalBounds{};
    };

    irige::scene::Camera cam;
    cam.position = glm::vec3{0.0f, 1.5f, 0.0f};
    cam.yaw_deg = -90.0f;
    cam.pitch_deg = 0.0f;
    const glm::mat4 view = cam.view_matrix();
    const glm::mat4 proj = cam.projection_matrix(1.0f);

    const irige::scene::Ray center_ray = irige::scene::screen_point_to_ray(
        glm::vec2{400.0f, 400.0f}, glm::vec2{0.0f, 0.0f}, glm::vec2{800.0f, 800.0f}, view, proj);
    IRIGE_CHECK(std::abs(center_ray.direction.z + 1.0f) < 1e-4f);

    irige::scene::PickResult hit = irige::scene::pick_scene_node(
        scene, center_ray, lookup_cb, &bounds_ctx, scene.camera_node_id());
    IRIGE_CHECK(hit.hit && hit.node_id == pillar->id);

    const irige::scene::NodeId front_id = scene.add_node("FrontProxy", irige::scene::NodeType::Empty);
    auto* front = scene.find_node(front_id);
    IRIGE_CHECK(front != nullptr);
    front->transform.position = glm::vec3{0.0f, 1.5f, -10.0f};
    hit = irige::scene::pick_scene_node(scene, center_ray, lookup_cb, &bounds_ctx, scene.camera_node_id());
    IRIGE_CHECK(hit.hit && hit.node_id == front_id);
    front->active = false;

    pillar->transform.position = glm::vec3{0.0f, 0.0f, -10.0f};
    pillar->transform.rotation_deg = glm::vec3{0.0f, 45.0f, 0.0f};
    float dummy_t = 0.0f;
    const irige::scene::Ray vertical_corner_ray{glm::vec3{0.65f, 10.0f, -9.35f}, glm::vec3{0.0f, -1.0f, 0.0f}};
    IRIGE_CHECK(!irige::scene::intersect_ray_obb(
        vertical_corner_ray,
        scene.world_matrix(pillar->id),
        glm::vec3{-0.7f, 0.0f, -0.7f},
        glm::vec3{0.7f, 3.2f, 0.7f},
        dummy_t));

    const irige::scene::Ray sky_ray{glm::vec3{-50.0f, 20.0f, 0.0f}, glm::normalize(glm::vec3{-1.0f, 1.0f, 0.0f})};
    hit = irige::scene::pick_scene_node(scene, sky_ray, lookup_cb, &bounds_ctx, scene.camera_node_id());
    IRIGE_CHECK(!hit.hit && hit.node_id == irige::scene::kInvalidNodeId);

    auto* sun_node = scene.find_node(scene.sun_node_id());
    IRIGE_CHECK(sun_node != nullptr);
    const irige::scene::Ray sun_ray{sun_node->transform.position + glm::vec3{0.0f, 0.0f, 8.0f}, glm::vec3{0.0f, 0.0f, -1.0f}};
    hit = irige::scene::pick_scene_node(scene, sun_ray, lookup_cb, &bounds_ctx, scene.camera_node_id());
    IRIGE_CHECK(hit.hit && hit.node_id == sun_node->id);

    auto* swarm_proxy = scene.find_node(scene.swarm_node_id());
    IRIGE_CHECK(swarm_proxy != nullptr);
    swarm_proxy->transform.position = glm::vec3{25.0f, 5.0f, 0.0f};
    const irige::scene::Ray swarm_ray{swarm_proxy->transform.position + glm::vec3{0.0f, 0.0f, 8.0f}, glm::vec3{0.0f, 0.0f, -1.0f}};
    hit = irige::scene::pick_scene_node(scene, swarm_ray, lookup_cb, &bounds_ctx, scene.camera_node_id());
    IRIGE_CHECK(hit.hit && hit.node_id == swarm_proxy->id);

    auto* player = scene.find_node(scene.player_node_id());
    IRIGE_CHECK(player != nullptr);
    player->transform.position = glm::vec3{-20.0f, 3.0f, 15.0f};
    const irige::scene::Ray player_ray{
        glm::vec3{-20.0f, 3.9f, 22.0f},
        glm::vec3{0.0f, 0.0f, -1.0f},
    };
    hit = irige::scene::pick_scene_node(scene, player_ray, lookup_cb, &bounds_ctx, scene.camera_node_id());
    IRIGE_CHECK(hit.hit && hit.node_id == player->id);

    auto* beacon = scene.find_node(scene.beacon_audio_node_id());
    IRIGE_CHECK(beacon != nullptr);
    beacon->transform.position = glm::vec3{35.0f, 8.0f, -15.0f};
    const irige::scene::Ray beacon_ray{
        beacon->transform.position + glm::vec3{0.0f, 0.0f, 6.0f},
        glm::vec3{0.0f, 0.0f, -1.0f},
    };
    hit = irige::scene::pick_scene_node(scene, beacon_ray, lookup_cb, &bounds_ctx, scene.camera_node_id());
    IRIGE_CHECK(hit.hit && hit.node_id == beacon->id);

    std::cout << "[PASS] test_viewport_picking\n";
    return 0;
}

}  // namespace irige::tests
