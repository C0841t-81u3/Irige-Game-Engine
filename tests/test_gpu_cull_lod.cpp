#include "tests/test_harness.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "core/arena.hpp"
#include "core/profiler.hpp"
#include "core/timer.hpp"
#include "editor/editor_app.hpp"
#include "irige/c_api.h"
#include "rhi/framebuffer.hpp"
#include "rhi/gl_loader.hpp"
#include "rhi/gpu_cull_pass.hpp"
#include "rhi/instanced_pass.hpp"
#include "rhi/mesh_library.hpp"
#include "rhi/shadow_pass.hpp"
#include "runtime/engine_runtime.hpp"
#include "scene/camera.hpp"
#include "scene/scene.hpp"
#include "scene/scene_serializer.hpp"

namespace irige::tests {

namespace {

void fill_box_frustum_planes(float out[24], float min_x, float max_x, float min_y, float max_y, float min_z, float max_z) noexcept {
    // 6 inward-facing half-space planes: dot(n, p) + d >= 0
    const float vals[24] = {
         1.0f,  0.0f,  0.0f, -min_x,
        -1.0f,  0.0f,  0.0f,  max_x,
         0.0f,  1.0f,  0.0f, -min_y,
         0.0f, -1.0f,  0.0f,  max_y,
         0.0f,  0.0f,  1.0f, -min_z,
         0.0f,  0.0f, -1.0f,  max_z,
    };
    for (int i = 0; i < 24; ++i) {
        out[i] = vals[i];
    }
}

IrigeGpuRawInstance make_raw(
    float x,
    float y,
    float z,
    float scale,
    float yaw,
    std::uint32_t mesh_id,
    bool active = true) noexcept {
    IrigeGpuRawInstance raw{};
    raw.pos_scale[0] = x;
    raw.pos_scale[1] = y;
    raw.pos_scale[2] = z;
    raw.pos_scale[3] = scale;
    raw.color_roughness[0] = 0.25f + 0.15f * static_cast<float>(mesh_id);
    raw.color_roughness[1] = 0.55f;
    raw.color_roughness[2] = 0.85f;
    raw.color_roughness[3] = 0.35f;
    raw.yaw_mesh_radius_flags[0] = yaw;
    raw.yaw_mesh_radius_flags[1] = static_cast<float>(mesh_id);
    raw.yaw_mesh_radius_flags[2] = scale * 1.65f;
    raw.yaw_mesh_radius_flags[3] = active ? 1.0f : 0.0f;
    return raw;
}

}  // namespace

int test_gpu_cull_lod_headless(const std::filesystem::path& project_root) {
    static_assert(sizeof(IrigeGpuRawInstance) == 48, "IrigeGpuRawInstance must stay tightly packed at 48 bytes");
    IRIGE_CHECK(IRIGE_ECS_MAX_ENTITIES == 65536u);
    IRIGE_CHECK(IRIGE_ECS_LOD_COUNT == 3u);
    IRIGE_CHECK(IRIGE_ECS_MESH_COUNT == 3u);

    // Quality preset LOD distance scaling
    const auto lod_low = irige::rhi::lod_distances_for_preset(irige::rhi::QualityPreset::Low, 45.0f, 110.0f);
    const auto lod_high = irige::rhi::lod_distances_for_preset(irige::rhi::QualityPreset::High, 45.0f, 110.0f);
    const auto lod_ultra = irige::rhi::lod_distances_for_preset(irige::rhi::QualityPreset::Ultra, 45.0f, 110.0f);
    IRIGE_CHECK(lod_low.lod1 < lod_high.lod1 && lod_low.lod2 < lod_high.lod2);
    IRIGE_CHECK(lod_ultra.lod1 > lod_high.lod1 && lod_ultra.lod2 > lod_high.lod2);
    IRIGE_CHECK(lod_low.lod2 >= lod_low.lod1 + 8.0f);

    // Backwards-compatible & round-trip [swarm] GPU/LOD serialization
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path temp_dir = fs::temp_directory_path(ec) / "irige_gpu_cull_scene_test";
    fs::create_directories(temp_dir, ec);
    const fs::path legacy_scene_path = temp_dir / "legacy_swarm.irige";
    const fs::path new_scene_path = temp_dir / "gpu_lod_swarm.irige";
    irige::scene::Scene src_scene;
    src_scene.reset_default(irige::rhi::QualityPreset::High);
    irige::scene::Camera dummy_cam;
    std::string ser_err;
    src_scene.swarm().entity_count = 50000u;
    src_scene.swarm().frustum_culling = false;
    src_scene.swarm().use_gpu_culling = false;
    src_scene.swarm().lod1_distance = 28.5f;
    src_scene.swarm().lod2_distance = 74.0f;
    IRIGE_CHECK(irige::scene::SceneSerializer::save(new_scene_path, src_scene, dummy_cam, ser_err));

    {
        std::ifstream ifs(new_scene_path);
        std::ofstream ofs(legacy_scene_path);
        IRIGE_CHECK(static_cast<bool>(ifs) && static_cast<bool>(ofs));
        std::string line;
        while (std::getline(ifs, line)) {
            if (line.rfind("use_gpu_culling", 0) == 0 ||
                line.rfind("lod1_distance", 0) == 0 ||
                line.rfind("lod2_distance", 0) == 0) {
                continue;
            }
            ofs << line << "\n";
        }
    }
    irige::scene::Scene legacy_loaded;
    IRIGE_CHECK(irige::scene::SceneSerializer::load(legacy_scene_path, legacy_loaded, dummy_cam, ser_err));
    IRIGE_CHECK(legacy_loaded.swarm().entity_count == 50000u);
    IRIGE_CHECK(!legacy_loaded.swarm().frustum_culling);
    IRIGE_CHECK(legacy_loaded.swarm().use_gpu_culling);
    IRIGE_CHECK(std::abs(legacy_loaded.swarm().lod1_distance - 45.0f) < 1e-4f);
    IRIGE_CHECK(std::abs(legacy_loaded.swarm().lod2_distance - 110.0f) < 1e-4f);

    irige::scene::Scene dst_scene;
    IRIGE_CHECK(irige::scene::SceneSerializer::load(new_scene_path, dst_scene, dummy_cam, ser_err));
    IRIGE_CHECK(dst_scene.swarm().entity_count == 50000u);
    IRIGE_CHECK(!dst_scene.swarm().use_gpu_culling);
    IRIGE_CHECK(std::abs(dst_scene.swarm().lod1_distance - 28.5f) < 1e-3f);
    IRIGE_CHECK(std::abs(dst_scene.swarm().lod2_distance - 74.0f) < 1e-3f);
    fs::remove_all(temp_dir, ec);

    // 50,000-entity spawn + step + raw GPU pack with zero C++ heap allocations
    IrigeEcsWorld* world = irige_ecs_create(IRIGE_ECS_MAX_ENTITIES);
    IRIGE_CHECK(world != nullptr);
    IRIGE_CHECK(irige_ecs_capacity(world) == 65536u);
    const std::uint32_t spawned = irige_ecs_spawn_grid(world, 50000u, 220.0f, 18.0f, 77u, 4u, 2026u);
    IRIGE_CHECK(spawned == 50000u);

    std::vector<IrigeGpuRawInstance> raw_buf(50000u);
    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    irige_ecs_step(world, 1.0f / 60.0f, 100.0f, 1.0f, 220.0f, 18.0f, 77u);
    const std::uint32_t packed = irige_ecs_pack_raw_instances(world, raw_buf.data(), 50000u);
    g_track_allocs.store(false, std::memory_order_relaxed);

    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
    IRIGE_CHECK(packed == 50000u);
    IRIGE_CHECK(raw_buf[0].pos_scale[3] > 0.0f);
    IRIGE_CHECK(std::abs(raw_buf[49999].yaw_mesh_radius_flags[2] - raw_buf[49999].pos_scale[3] * 1.65f) < 1e-5f);

    irige_ecs_destroy(world);
    (void)project_root;
    std::cout << "[PASS] test_gpu_cull_lod_headless\n";
    return 0;
}

int test_gpu_cull_lod_gpu(const std::filesystem::path& project_root, GlTestContext& gl) {
    if (!gl.available || !gl.renderer) {
        std::cout << "[SKIP] test_gpu_cull_lod_gpu\n";
        return 0;
    }

    while (irige::rhi::gl::GetError() != GL_NO_ERROR) {}

    // 1. Verify multi-LOD MeshLibrary submesh layout & strict triangle reduction
    irige::rhi::MeshLibrary meshes;
    IRIGE_CHECK(meshes.create());
    IRIGE_CHECK(irige::rhi::MeshLibrary::kMeshFamilies == 3u);
    IRIGE_CHECK(irige::rhi::MeshLibrary::kLodLevels == 3u);
    IRIGE_CHECK(irige::rhi::MeshLibrary::kTotalSubmeshes == 9u);

    for (std::size_t fam = 0; fam < irige::rhi::MeshLibrary::kMeshFamilies; ++fam) {
        const auto tris0 = meshes.submesh(fam, 0u).index_count / 3u;
        const auto tris1 = meshes.submesh(fam, 1u).index_count / 3u;
        const auto tris2 = meshes.submesh(fam, 2u).index_count / 3u;
        IRIGE_CHECK(tris0 > tris1 && tris1 > tris2 && tris2 >= 12u);
        IRIGE_CHECK(tris1 * 2u <= tris0 + 4u);  // ~45% LOD1 target
        IRIGE_CHECK(tris2 * 5u <= tris0 + 4u);  // ~15% LOD2 target
    }

    // 2. Initialize GpuCullPass & InstancedPass
    const auto resolve = [&](const char* rel) {
        return (project_root / rel).string();
    };

    irige::rhi::InstancedPass instanced;
    IRIGE_CHECK(instanced.init(resolve("shaders/pbr_instanced.vert"), resolve("shaders/pbr_instanced.frag")));

    irige::rhi::GpuCullPass gpu_cull;
    IRIGE_CHECK(gpu_cull.init(
        resolve("shaders/cull_lod_count.comp"),
        resolve("shaders/cull_lod_prefix.comp"),
        resolve("shaders/cull_lod_scatter.comp")));

    // 3. Deterministic bucket + LOD + frustum cull + prefix scan + transform scatter verification
    // Frustum box: x in [-40, 40], y in [-40, 40], z in [0, 200]; camera at (0, 0, 0).
    // lod1 = 30.0, lod2 = 80.0
    float box_planes[24]{};
    fill_box_frustum_planes(box_planes, -40.0f, 40.0f, -40.0f, 40.0f, 0.0f, 200.0f);

    const std::array<IrigeGpuRawInstance, 10> sample_raw = {
        make_raw( 0.0f, 0.0f,  10.0f, 1.0f, 0.2f, 0u, true),   // Mesh 0, LOD0 (dist ~10) -> bucket 0
        make_raw( 1.0f, 0.0f,  12.0f, 1.5f, 0.4f, 0u, true),   // Mesh 0, LOD0 (dist ~12) -> bucket 0
        make_raw(-2.0f, 0.0f,  50.0f, 1.0f, 0.6f, 0u, true),   // Mesh 0, LOD1 (dist ~50) -> bucket 1
        make_raw( 3.0f, 0.0f, 120.0f, 2.0f, 0.8f, 0u, true),   // Mesh 0, LOD2 (dist ~120)-> bucket 2
        make_raw( 0.0f, 0.0f,  15.0f, 1.0f, 1.0f, 1u, true),   // Mesh 1, LOD0             -> bucket 3
        make_raw( 0.0f, 0.0f,  95.0f, 1.0f, 1.2f, 1u, true),   // Mesh 1, LOD2             -> bucket 5
        make_raw( 0.0f, 0.0f,  45.0f, 1.2f, 1.4f, 2u, true),   // Mesh 2, LOD1             -> bucket 7
        make_raw( 0.0f, 0.0f, -20.0f, 1.0f, 0.0f, 0u, true),   // Culled (behind z = 0)
        make_raw(90.0f, 0.0f,  25.0f, 1.0f, 0.0f, 1u, true),   // Culled (outside x > 40)
        make_raw( 0.0f, 0.0f,  10.0f, 1.0f, 0.0f, 2u, false),  // Inactive (flags = 0)
    };

    gpu_cull.begin_frame();
    gpu_cull.upload_raw_instances(meshes, sample_raw);
    const auto culled_dispatch = gpu_cull.dispatch(
        meshes,
        static_cast<std::uint32_t>(sample_raw.size()),
        box_planes,
        true,
        glm::vec3{0.0f, 0.0f, 0.0f},
        30.0f,
        80.0f,
        true);
    IRIGE_CHECK(culled_dispatch.valid);

    std::array<irige::rhi::DrawElementsIndirectCommand, irige::rhi::GpuCullPass::kBuckets> cmds{};
    std::array<IrigeInstanceData, 10> out_inst{};
    std::array<std::uint32_t, irige::rhi::GpuCullPass::kBuckets> counts{};
    IRIGE_CHECK(gpu_cull.readback_last_dispatch(cmds, out_inst, &counts));

    const std::array<std::uint32_t, 9> expected_counts = {2u, 1u, 1u, 1u, 0u, 1u, 0u, 1u, 0u};
    std::uint32_t running_base = 0u;
    for (std::size_t b = 0; b < 9u; ++b) {
        IRIGE_CHECK(counts[b] == expected_counts[b]);
        const auto& sub = meshes.submesh_slot(b);
        IRIGE_CHECK(cmds[b].count == sub.index_count);
        IRIGE_CHECK(cmds[b].first_index == sub.first_index);
        IRIGE_CHECK(cmds[b].base_vertex == sub.base_vertex);
        IRIGE_CHECK(cmds[b].instance_count == expected_counts[b]);
        IRIGE_CHECK(cmds[b].base_instance == running_base);
        running_base += expected_counts[b];
    }
    IRIGE_CHECK(running_base == 7u);

    // Check scattered transform + color at Mesh 2 LOD1 (slot index 6)
    const IrigeInstanceData& crate_lod1 = out_inst[cmds[7].base_instance];
    IRIGE_CHECK(std::abs(crate_lod1.model[5] - 1.2f) < 1e-4f);
    IRIGE_CHECK(std::abs(crate_lod1.model[14] - 45.0f) < 1e-4f);
    IRIGE_CHECK(std::abs(crate_lod1.color_roughness[0] - (0.25f + 0.30f)) < 1e-4f);

    // With culling disabled, both behind/outside active entities survive while inactive stays skipped (9 active)
    const auto unculled_dispatch = gpu_cull.dispatch(
        meshes,
        static_cast<std::uint32_t>(sample_raw.size()),
        box_planes,
        false,
        glm::vec3{0.0f, 0.0f, 0.0f},
        30.0f,
        80.0f,
        false);
    IRIGE_CHECK(unculled_dispatch.valid);
    IRIGE_CHECK(gpu_cull.readback_last_dispatch(cmds, {}, &counts));
    std::uint32_t total_unculled = 0u;
    for (std::uint32_t c : counts) {
        total_unculled += c;
    }
    IRIGE_CHECK(total_unculled == 9u);

    // 4. Render 50,000 live entities via 1 GPU glMultiDrawElementsIndirect call into FBO (0 CPU allocs)
    IrigeEcsWorld* world = irige_ecs_create(IRIGE_ECS_MAX_ENTITIES);
    IRIGE_CHECK(world != nullptr);
    IRIGE_CHECK(irige_ecs_spawn_grid(world, 50000u, 220.0f, 8.0f, 99u, 4u, 2026u) == 50000u);

    std::vector<IrigeGpuRawInstance> raw50k(50000u);
    irige::rhi::Framebuffer fbo;
    IRIGE_CHECK(fbo.create(320, 180));

    irige::scene::Camera cam;
    cam.position = glm::vec3{0.0f, 18.0f, 42.0f};
    const glm::mat4 vp = cam.projection_matrix(320.0f / 180.0f) * cam.view_matrix();
    float vp_planes[24]{};
    {
        const glm::vec4 r0{vp[0][0], vp[1][0], vp[2][0], vp[3][0]};
        const glm::vec4 r1{vp[0][1], vp[1][1], vp[2][1], vp[3][1]};
        const glm::vec4 r2{vp[0][2], vp[1][2], vp[2][2], vp[3][2]};
        const glm::vec4 r3{vp[0][3], vp[1][3], vp[2][3], vp[3][3]};
        const glm::vec4 raw_p[6] = {r3 + r0, r3 - r0, r3 + r1, r3 - r1, r3 + r2, r3 - r2};
        for (int p = 0; p < 6; ++p) {
            const float inv = 1.0f / glm::length(glm::vec3(raw_p[p]));
            vp_planes[p * 4 + 0] = raw_p[p].x * inv;
            vp_planes[p * 4 + 1] = raw_p[p].y * inv;
            vp_planes[p * 4 + 2] = raw_p[p].z * inv;
            vp_planes[p * 4 + 3] = raw_p[p].w * inv;
        }
    }

    irige::rhi::FrameUniforms fu{};
    fu.view_proj = vp;
    fu.camera_pos = cam.position;
    fu.sun_dir = glm::normalize(glm::vec3{0.4f, 0.8f, 0.4f});
    fu.sun_color = glm::vec3{2.4f, 2.2f, 2.0f};

    auto run_50k_gpu_frame = [&]() noexcept -> irige::rhi::GpuCullDispatch {
        gpu_cull.begin_frame();
        const std::uint32_t count50k = irige_ecs_pack_raw_instances(world, raw50k.data(), 50000u);
        gpu_cull.upload_raw_instances(meshes, std::span<const IrigeGpuRawInstance>{raw50k.data(), count50k});
        const auto dispatch_res = gpu_cull.dispatch(meshes, count50k, vp_planes, true, cam.position, 25.0f, 65.0f, true);
        fbo.bind();
        irige::rhi::gl::Enable(GL_DEPTH_TEST);
        irige::rhi::gl::Viewport(0, 0, 320, 180);
        irige::rhi::gl::ClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        irige::rhi::gl::Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        (void)instanced.render_external_indirect(
            fu,
            meshes,
            dispatch_res.out_ssbo,
            dispatch_res.out_offset,
            dispatch_res.out_size,
            dispatch_res.indirect_buf,
            dispatch_res.indirect_offset,
            irige::rhi::GpuCullPass::kBuckets);
        fbo.unbind();
        return dispatch_res;
    };

    // Warm up driver shader/FBO pipeline state before steady-state 0-allocation assertion
    for (int warm = 0; warm < 2; ++warm) {
        (void)run_50k_gpu_frame();
    }

    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    const auto d50k = run_50k_gpu_frame();
    g_track_allocs.store(false, std::memory_order_relaxed);

    std::array<std::uint8_t, 320 * 180 * 4> rgba{};
    fbo.bind();
    irige::rhi::gl::ReadPixels(0, 0, 320, 180, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    fbo.unbind();

    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
    IRIGE_CHECK(d50k.valid);
    IRIGE_CHECK(gpu_cull.readback_last_dispatch(cmds, {}, &counts));
    std::uint32_t lod_totals[3]{};
    for (std::size_t fam = 0; fam < 3u; ++fam) {
        lod_totals[0] += counts[fam * 3u + 0u];
        lod_totals[1] += counts[fam * 3u + 1u];
        lod_totals[2] += counts[fam * 3u + 2u];
    }
    IRIGE_CHECK(lod_totals[0] + lod_totals[1] + lod_totals[2] > 0u);
    IRIGE_CHECK(lod_totals[0] + lod_totals[1] + lod_totals[2] < 50000u);

    std::size_t lit_pixels = 0u;
    for (std::size_t i = 0; i < rgba.size(); i += 4u) {
        if (rgba[i] > 5u || rgba[i + 1u] > 5u || rgba[i + 2u] > 5u) {
            ++lit_pixels;
        }
    }
    IRIGE_CHECK(lit_pixels > 100u);

    fbo.destroy();
    irige_ecs_destroy(world);
    gpu_cull.shutdown();
    instanced.shutdown();
    meshes.destroy();
    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

    std::cout << "[PASS] test_gpu_cull_lod_gpu\n";
    return 0;
}

int run_editor_gpu_cull_lod_checks(
    irige::editor::EditorApp& editor,
    irige::core::LinearArena& arena,
    irige::core::FrameTimer& timer) {
    auto& sw = editor.scene().swarm();
    sw.entity_count = 50000u;
    sw.use_gpu_culling = true;
    sw.frustum_culling = true;
    editor.respawn_swarm();

    for (int i = 0; i < 4; ++i) {
        editor.tick_and_render(arena, timer);
    }
    IRIGE_CHECK(editor.last_total_entities() == 50000u);
    IRIGE_CHECK(editor.last_draw_calls() == 17u);
    IRIGE_CHECK(editor.last_visible_entities() > 0u && editor.last_visible_entities() < 50000u);

    // Steady-state Stopped frames with 50,000 GPU-culled entities: strictly 0 allocs
    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_imgui_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    for (int i = 0; i < 5; ++i) {
        editor.tick_and_render(arena, timer);
    }
    g_track_allocs.store(false, std::memory_order_relaxed);
    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
    IRIGE_CHECK(g_imgui_allocs.load(std::memory_order_relaxed) == 0);
    IRIGE_CHECK(editor.profiler().stats(irige::core::ProfilePass::GpuCull).raw_ms > 0.0);

    // Playing frames with 50,000 GPU-culled entities: strictly 0 allocs
    editor.enter_play_mode();
    editor.tick_and_render(arena, timer);
    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_imgui_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    for (int i = 0; i < 5; ++i) {
        editor.tick_and_render(arena, timer);
    }
    g_track_allocs.store(false, std::memory_order_relaxed);
    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
    IRIGE_CHECK(g_imgui_allocs.load(std::memory_order_relaxed) == 0);
    editor.stop_play_mode();

    // Live toggle to CPU culling fallback cleanly works
    editor.scene().swarm().use_gpu_culling = false;
    editor.tick_and_render(arena, timer);
    IRIGE_CHECK(editor.last_draw_calls() >= 15u && editor.last_draw_calls() <= 17u);
    IRIGE_CHECK(editor.last_visible_entities() > 0u && editor.last_visible_entities() < 50000u);

    editor.scene().swarm().use_gpu_culling = true;
    editor.scene().swarm().entity_count = 10000u;
    editor.respawn_swarm();
    editor.tick_and_render(arena, timer);
    return 0;
}

}  // namespace irige::tests
