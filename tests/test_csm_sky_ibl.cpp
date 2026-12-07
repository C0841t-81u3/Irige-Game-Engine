#include "tests/test_harness.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>

#include "assets/gltf_importer.hpp"
#include "core/arena.hpp"
#include "core/timer.hpp"
#include "editor/editor_app.hpp"
#include "rhi/framebuffer.hpp"
#include "rhi/gl_loader.hpp"
#include "rhi/ibl_pass.hpp"
#include "rhi/mesh_pass.hpp"
#include "rhi/render_pipeline.hpp"
#include "rhi/shadow_pass.hpp"
#include "rhi/sky_pass.hpp"
#include "rhi/texture.hpp"
#include "runtime/engine_runtime.hpp"
#include "scene/camera.hpp"
#include "scene/scene.hpp"
#include "scene/scene_serializer.hpp"

namespace irige::tests {

namespace {

float max_mat4_diff(const glm::mat4& a, const glm::mat4& b) noexcept {
    float max_d = 0.0f;
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            max_d = std::max(max_d, std::abs(a[c][r] - b[c][r]));
        }
    }
    return max_d;
}

glm::ivec3 read_fbo_pixel(const irige::rhi::Framebuffer& fbo, int x, int y) noexcept {
    std::uint8_t px[4]{};
    fbo.bind();
    irige::rhi::gl::ReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    fbo.unbind();
    return glm::ivec3{px[0], px[1], px[2]};
}

int verify_editor_zero_alloc(
    irige::editor::EditorApp& editor,
    irige::core::LinearArena& arena,
    irige::core::FrameTimer& timer) {
    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_imgui_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    for (int i = 0; i < 5; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
        editor.tick_and_render(arena, timer);
    }
    g_track_allocs.store(false, std::memory_order_relaxed);
    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
    IRIGE_CHECK(g_imgui_allocs.load(std::memory_order_relaxed) == 0);
    return 0;
}

}  // namespace

int test_csm_sky_ibl_headless(const std::filesystem::path& project_root) {
    namespace fs = std::filesystem;
    std::error_code ec;

    // 1. Quality preset cascade resolution & PCF scaling checks
    IRIGE_CHECK(irige::rhi::shadow_resolution_for_preset(irige::rhi::QualityPreset::Low) == 1024);
    IRIGE_CHECK(irige::rhi::shadow_resolution_for_preset(irige::rhi::QualityPreset::Medium) == 2048);
    IRIGE_CHECK(irige::rhi::shadow_resolution_for_preset(irige::rhi::QualityPreset::High) == 2048);
    IRIGE_CHECK(irige::rhi::shadow_resolution_for_preset(irige::rhi::QualityPreset::Ultra) == 4096);
    IRIGE_CHECK(irige::rhi::shadow_pcf_radius_for_preset(irige::rhi::QualityPreset::Low) == 0);
    IRIGE_CHECK(irige::rhi::shadow_pcf_radius_for_preset(irige::rhi::QualityPreset::Medium) == 1);
    IRIGE_CHECK(irige::rhi::shadow_pcf_radius_for_preset(irige::rhi::QualityPreset::High) == 1);
    IRIGE_CHECK(irige::rhi::shadow_pcf_radius_for_preset(irige::rhi::QualityPreset::Ultra) == 2);

    // 2. IblPass BRDF integration LUT analytical sanity checks
    for (float ndotv : {0.08f, 0.25f, 0.6f, 0.98f}) {
        for (float rough : {0.06f, 0.35f, 0.75f, 0.98f}) {
            const glm::vec2 brdf = irige::rhi::IblPass::integrate_brdf(ndotv, rough);
            IRIGE_CHECK(std::isfinite(brdf.x) && std::isfinite(brdf.y));
            IRIGE_CHECK(brdf.x >= 0.0f && brdf.x <= 1.0f && brdf.y >= 0.0f && brdf.y <= 1.0f);
            IRIGE_CHECK(brdf.x + brdf.y <= 1.02f);
        }
    }
    const glm::vec2 smooth_center = irige::rhi::IblPass::integrate_brdf(0.95f, 0.06f);
    const glm::vec2 smooth_grazing = irige::rhi::IblPass::integrate_brdf(0.05f, 0.06f);
    IRIGE_CHECK(smooth_center.x > 0.85f && smooth_grazing.y > smooth_center.y + 0.1f);

    // 3. SkyPass dynamic horizon fog color elevation shift
    const glm::vec3 noon_sun = glm::normalize(glm::vec3{0.3f, 0.94f, -0.1f});
    const glm::vec3 sunset_sun = glm::normalize(glm::vec3{0.0f, 0.06f, -1.0f});
    const glm::vec3 sun_rad{3.2f, 2.45f, 1.75f};
    const glm::vec3 view_horiz = glm::normalize(glm::vec3{0.0f, 0.04f, -1.0f});
    const glm::vec3 noon_fog = irige::rhi::SkyPass::compute_horizon_fog_color(
        view_horiz, noon_sun, sun_rad, 2.2f, 1.0f);
    const glm::vec3 sunset_fog = irige::rhi::SkyPass::compute_horizon_fog_color(
        view_horiz, sunset_sun, sun_rad, 2.2f, 1.0f);
    IRIGE_CHECK(sunset_fog.r > sunset_fog.b * 1.5f);
    IRIGE_CHECK((sunset_fog.r / std::max(sunset_fog.b, 0.01f)) >
                (noon_fog.r / std::max(noon_fog.b, 0.01f)));

    // 4. .irige round-trip serialization + legacy Stage 5-11 compatibility + Snapshot restore
    irige::scene::Scene src_scene;
    src_scene.reset_default(irige::rhi::QualityPreset::High);
    irige::scene::Camera src_cam;
    src_scene.sun().csm_lambda = 0.78f;
    src_scene.sun().sky_turbidity = 4.1f;
    src_scene.sun().atmosphere_density = 1.45f;
    src_scene.sun().ibl_intensity = 1.35f;
    src_scene.sun().debug_cascades = true;

    const fs::path tmp_dir = fs::temp_directory_path(ec) / "irige_csm_sky_ibl_test";
    fs::create_directories(tmp_dir, ec);
    const fs::path new_scene_path = tmp_dir / "csm_sky_ibl.irige";
    const fs::path legacy_scene_path = tmp_dir / "legacy_sun.irige";
    std::string err;
    IRIGE_CHECK(irige::scene::SceneSerializer::save(new_scene_path, src_scene, src_cam, err));

    auto check_sun = [](const irige::scene::SunSettings& s, float lam, float turb, float dens, float ibl, bool dbg) {
        return std::abs(s.csm_lambda - lam) < 1e-4f && std::abs(s.sky_turbidity - turb) < 1e-4f &&
               std::abs(s.atmosphere_density - dens) < 1e-4f && std::abs(s.ibl_intensity - ibl) < 1e-4f &&
               s.debug_cascades == dbg;
    };

    irige::scene::Scene loaded_new;
    irige::scene::Camera loaded_cam;
    IRIGE_CHECK(irige::scene::SceneSerializer::load(new_scene_path, loaded_new, loaded_cam, err));
    IRIGE_CHECK(check_sun(loaded_new.sun(), 0.78f, 4.1f, 1.45f, 1.35f, true));

    {
        std::ifstream ifs(new_scene_path);
        std::ofstream ofs(legacy_scene_path);
        IRIGE_CHECK(static_cast<bool>(ifs) && static_cast<bool>(ofs));
        std::string line;
        while (std::getline(ifs, line)) {
            if (line.rfind("csm_lambda", 0) == 0 || line.rfind("sky_turbidity", 0) == 0 ||
                line.rfind("atmosphere_density", 0) == 0 || line.rfind("ibl_intensity", 0) == 0 ||
                line.rfind("debug_cascades", 0) == 0) {
                continue;
            }
            ofs << line << "\n";
        }
    }
    irige::scene::Scene loaded_legacy;
    IRIGE_CHECK(irige::scene::SceneSerializer::load(legacy_scene_path, loaded_legacy, loaded_cam, err));
    IRIGE_CHECK(check_sun(loaded_legacy.sun(), 0.65f, 2.2f, 1.0f, 0.85f, false));

    irige::scene::Scene default_scene;
    IRIGE_CHECK(irige::scene::SceneSerializer::load(
        project_root / "assets" / "scenes" / "default.irige", default_scene, loaded_cam, err));
    IRIGE_CHECK(check_sun(default_scene.sun(), 0.65f, 2.2f, 1.0f, 0.85f, false));

    const auto snap = loaded_new.capture_snapshot(loaded_cam);
    loaded_new.sun().csm_lambda = 0.1f;
    loaded_new.sun().sky_turbidity = 9.0f;
    loaded_new.sun().atmosphere_density = 0.2f;
    loaded_new.sun().ibl_intensity = 0.0f;
    loaded_new.sun().debug_cascades = false;
    loaded_new.restore_snapshot(snap, loaded_cam);
    IRIGE_CHECK(check_sun(loaded_new.sun(), 0.78f, 4.1f, 1.45f, 1.35f, true));

    fs::remove_all(tmp_dir, ec);
    std::cout << "[PASS] test_csm_sky_ibl_headless\n";
    return 0;
}

int test_csm_sky_ibl_gpu(
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& project_root,
    GlTestContext& gl) {
    if (!gl.available || !gl.window || !gl.renderer) {
        std::cout << "[SKIP] test_csm_sky_ibl_gpu\n";
        return 0;
    }

    while (irige::rhi::gl::GetError() != GL_NO_ERROR) {}
    irige::rhi::IRenderer* renderer = gl.renderer.get();

    // 1. 3-Cascade ShadowPass array setup, split distances & texel-snapped matrix stability
    irige::rhi::ShadowPass shadow_pass;
    const irige::rhi::ShadowShaderPaths spaths{
        (project_root / "shaders" / "shadow_terrain.vert").string(),
        (project_root / "shaders" / "shadow_terrain.frag").string(),
        (project_root / "shaders" / "shadow_instanced.vert").string(),
        (project_root / "shaders" / "shadow_instanced.frag").string(),
        (project_root / "shaders" / "shadow_mesh.vert").string(),
        (project_root / "shaders" / "shadow_mesh.frag").string()};
    IRIGE_CHECK(shadow_pass.init(spaths, 2048));
    IRIGE_CHECK(shadow_pass.is_valid() && shadow_pass.cascade_count() == 3u &&
                shadow_pass.vram_bytes() == static_cast<std::size_t>(2048) * 2048u * 4u * 3u);

    irige::scene::Camera test_cam;
    test_cam.position = glm::vec3{0.0f, 18.0f, 0.0f};
    test_cam.yaw_deg = -90.0f;
    test_cam.pitch_deg = -15.0f;
    const glm::vec3 sun_dir = glm::normalize(glm::vec3{0.0f, 1.0f, 0.85f});

    const auto csm_base = shadow_pass.compute_cascade_splits_and_matrices(
        sun_dir, test_cam.view_matrix(), 55.0f, 16.0f / 9.0f, 0.25f, 260.0f, 0.65f);
    IRIGE_CHECK(csm_base.split_depths[0] > 5.0f && csm_base.split_depths[0] < csm_base.split_depths[1] &&
                csm_base.split_depths[1] < csm_base.split_depths[2] &&
                std::abs(csm_base.split_depths[2] - 260.0f) < 1e-3f);
    IRIGE_CHECK(csm_base.ortho_radii[0] < csm_base.ortho_radii[1] &&
                csm_base.ortho_radii[1] < csm_base.ortho_radii[2]);

    const float texel0 = (2.0f * csm_base.ortho_radii[0]) / 2048.0f;
    irige::scene::Camera jitter_cam = test_cam;
    jitter_cam.position += glm::vec3{texel0 * 0.12f, 0.0f, 0.0f};
    const auto csm_jitter = shadow_pass.compute_cascade_splits_and_matrices(
        sun_dir, jitter_cam.view_matrix(), 55.0f, 16.0f / 9.0f, 0.25f, 260.0f, 0.65f);
    IRIGE_CHECK(max_mat4_diff(csm_base.light_view_projs[0], csm_jitter.light_view_projs[0]) < 1e-5f);

    irige::scene::Camera rot_cam = test_cam;
    rot_cam.yaw_deg += 37.0f;
    rot_cam.pitch_deg = -30.0f;
    const auto csm_rot = shadow_pass.compute_cascade_splits_and_matrices(
        sun_dir, rot_cam.view_matrix(), 55.0f, 16.0f / 9.0f, 0.25f, 260.0f, 0.65f);
    for (std::size_t c = 0; c < 3u; ++c) {
        IRIGE_CHECK(std::abs(csm_base.ortho_radii[c] - csm_rot.ortho_radii[c]) < 1e-4f);
    }

    // 2. Multi-cascade shadow occlusion + Debug Cascade Tint verification in offscreen FBO
    irige::rhi::Framebuffer fbo;
    IRIGE_CHECK(fbo.create(256, 256));
    irige::rhi::MeshPass mesh_pass;
    IRIGE_CHECK(mesh_pass.init(
        (project_root / "shaders" / "pbr_mesh.vert").string(),
        (project_root / "shaders" / "pbr_mesh.frag").string()));
    irige::assets::GpuMeshModel pillar_model;
    std::string model_err;
    IRIGE_CHECK(irige::assets::GltfImporter::load(
        project_root / "assets" / "models" / "sample_pillar.glb", pillar_model, model_err));
    irige::rhi::IblPass ibl_pass;
    IRIGE_CHECK(ibl_pass.init() && ibl_pass.resolution() == 128 &&
                ibl_pass.vram_bytes() == static_cast<std::size_t>(128) * 128u * 4u);

    const std::array<irige::rhi::MeshVertex, 4> wide_ground{{
        {{-240.0f, 0.0f,  40.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
        {{ 240.0f, 0.0f,  40.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
        {{ 240.0f, 0.0f, -240.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
        {{-240.0f, 0.0f, -240.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
    }};
    const std::array<std::uint32_t, 6> wide_idx{{0u, 1u, 2u, 0u, 2u, 3u}};
    renderer->upload_terrain(irige::rhi::MeshDataView{wide_ground, wide_idx});

    const std::array<float, 3> cascade_z{{-12.0f, -52.0f, -135.0f}};
    irige::scene::Camera csm_cam;
    csm_cam.position = glm::vec3{0.0f, 4.0f, 0.0f};
    csm_cam.yaw_deg = -90.0f;
    csm_cam.pitch_deg = -4.0f;
    const auto live_csm = shadow_pass.compute_cascade_splits_and_matrices(
        sun_dir, csm_cam.view_matrix(), 55.0f, 1.0f, 0.25f, 260.0f, 0.65f);

    for (std::size_t c = 0; c < 3u; ++c) {
        shadow_pass.begin_cascade(c, live_csm.light_view_projs[c]);
        shadow_pass.draw_terrain(*renderer, glm::mat4{1.0f});
        for (float pz : cascade_z) {
            const glm::mat4 m = glm::scale(
                glm::translate(glm::mat4{1.0f}, glm::vec3{0.0f, 0.0f, pz}),
                glm::vec3{4.0f, 6.0f, 4.0f});
            shadow_pass.draw_model(pillar_model, m);
        }
        shadow_pass.end();
    }

    auto probe_ground_shadow = [&](float target_z, float shadow_on, float debug_on) -> glm::ivec3 {
        irige::scene::Camera probe_cam;
        probe_cam.position = glm::vec3{0.0f, 8.0f, target_z - 5.0f};
        probe_cam.yaw_deg = -90.0f;
        probe_cam.pitch_deg = -85.0f;

        irige::rhi::FrameUniforms pf{};
        pf.view_matrix = csm_cam.view_matrix();
        pf.view_proj = probe_cam.projection_matrix(1.0f) * probe_cam.view_matrix();
        pf.inv_view_proj = glm::inverse(pf.view_proj);
        pf.light_view_projs = live_csm.light_view_projs;
        pf.cascade_splits = glm::vec3{
            live_csm.split_depths[0], live_csm.split_depths[1], live_csm.split_depths[2]};
        pf.camera_pos = probe_cam.position;
        pf.sun_dir = sun_dir;
        pf.sun_color = glm::vec3{3.2f, 2.5f, 1.8f};
        pf.fog_density = 0.0f;
        pf.shadow_map_texture = shadow_pass.depth_texture();
        pf.brdf_lut_texture = ibl_pass.brdf_lut_texture();
        pf.shadow_enabled = shadow_on;
        pf.shadow_bias = 0.0012f;
        pf.debug_cascades = debug_on;

        fbo.bind();
        renderer->resize(256, 256);
        renderer->begin_frame();
        renderer->draw_terrain(pf);
        fbo.unbind();
        return read_fbo_pixel(fbo, 128, 128);
    };

    for (float pz : cascade_z) {
        IRIGE_CHECK(probe_ground_shadow(pz, 0.0f, 0.0f).r >
                    probe_ground_shadow(pz, 1.0f, 0.0f).r + 12);
    }
    const glm::ivec3 dbg_c0 = probe_ground_shadow(-12.0f, 1.0f, 1.0f);
    const glm::ivec3 dbg_c2 = probe_ground_shadow(-135.0f, 1.0f, 1.0f);
    IRIGE_CHECK(dbg_c0.g > dbg_c0.r + 10 && dbg_c2.r > dbg_c2.g + 10);

    // 3. SkyPass sun-elevation color shift (high noon vs low sunset) & early-Z rejection
    irige::rhi::SkyPass sky_pass;
    IRIGE_CHECK(sky_pass.init(
        (project_root / "shaders" / "sky_atmosphere.vert").string(),
        (project_root / "shaders" / "sky_atmosphere.frag").string()));

    auto render_sky_probe = [&](float elev_deg, bool with_occluder) -> std::pair<glm::ivec3, glm::ivec3> {
        irige::scene::Camera sky_cam;
        sky_cam.position = glm::vec3{0.0f, 20.0f, 0.0f};
        sky_cam.yaw_deg = -90.0f;
        sky_cam.pitch_deg = 12.0f;

        irige::rhi::FrameUniforms sf{};
        sf.view_matrix = sky_cam.view_matrix();
        sf.view_proj = sky_cam.projection_matrix(1.0f) * sf.view_matrix;
        sf.inv_view_proj = glm::inverse(sf.view_proj);
        sf.camera_pos = sky_cam.position;
        const float er = glm::radians(elev_deg);
        sf.sun_dir = glm::normalize(glm::vec3{0.0f, std::sin(er), -std::cos(er)});
        sf.sun_color = glm::vec3{3.2f, 2.45f, 1.75f};
        sf.fog_density = 0.0f;
        sf.sky_turbidity = 2.6f;

        fbo.bind();
        renderer->resize(256, 256);
        renderer->begin_frame();
        if (with_occluder) {
            const glm::mat4 occ_mat = glm::scale(
                glm::translate(glm::mat4{1.0f}, glm::vec3{0.0f, 16.0f, -12.0f}),
                glm::vec3{8.0f, 8.0f, 8.0f});
            mesh_pass.draw_model(sf, pillar_model, occ_mat, glm::vec3{1.0f}, 0.0f, 0.9f);
        }
        sky_pass.draw(sf);
        fbo.unbind();
        return {read_fbo_pixel(fbo, 128, with_occluder ? 128 : 70), read_fbo_pixel(fbo, 128, 225)};
    };

    const auto [noon_horiz, noon_zenith] = render_sky_probe(72.0f, false);
    const auto [sunset_horiz, sunset_zenith] = render_sky_probe(4.0f, false);
    const auto [occ_center, occ_sky_top] = render_sky_probe(72.0f, true);
    (void)sunset_zenith;
    IRIGE_CHECK(noon_zenith.b > noon_zenith.r + 15);
    IRIGE_CHECK(sunset_horiz.r > sunset_horiz.b + 20);
    IRIGE_CHECK(sunset_horiz.r > noon_horiz.r || sunset_horiz.b < noon_horiz.b);
    IRIGE_CHECK(glm::length(glm::vec3(occ_center) - glm::vec3(occ_sky_top)) > 20.0f);

    // 4. IblPass BRDF LUT metallic/rough specular & indirect response
    auto render_ibl_probe = [&](float ibl_int, float metallic_scale, float rough_scale) -> glm::ivec3 {
        irige::scene::Camera mcam;
        mcam.position = glm::vec3{0.0f, 2.0f, 5.5f};
        mcam.yaw_deg = -90.0f;
        mcam.pitch_deg = 0.0f;

        irige::rhi::FrameUniforms mf{};
        mf.view_matrix = mcam.view_matrix();
        mf.view_proj = mcam.projection_matrix(1.0f) * mf.view_matrix;
        mf.inv_view_proj = glm::inverse(mf.view_proj);
        mf.camera_pos = mcam.position;
        mf.sun_dir = glm::normalize(glm::vec3{0.0f, 0.25f, -1.0f});
        mf.sun_color = glm::vec3{3.2f, 2.45f, 1.75f};
        mf.fog_density = 0.0f;
        mf.ibl_intensity = ibl_int;
        mf.brdf_lut_texture = ibl_pass.brdf_lut_texture();

        fbo.bind();
        renderer->resize(256, 256);
        renderer->begin_frame();
        mesh_pass.draw_model(
            mf, pillar_model, glm::scale(glm::mat4{1.0f}, glm::vec3{1.5f}),
            glm::vec3{0.9f, 0.85f, 0.8f}, metallic_scale, rough_scale);
        fbo.unbind();
        return read_fbo_pixel(fbo, 128, 128);
    };

    const glm::ivec3 ibl_off = render_ibl_probe(0.0f, 1.0f, 0.1f);
    const glm::ivec3 ibl_glossy = render_ibl_probe(1.25f, 1.0f, 0.08f);
    const glm::ivec3 ibl_rough = render_ibl_probe(1.25f, 0.0f, 0.95f);
    IRIGE_CHECK(ibl_glossy.r + ibl_glossy.g + ibl_glossy.b >
                ibl_off.r + ibl_off.g + ibl_off.b + 40);
    IRIGE_CHECK(glm::length(glm::vec3(ibl_glossy) - glm::vec3(ibl_rough)) > 10.0f);

    sky_pass.shutdown();
    ibl_pass.shutdown();
    pillar_model.destroy();
    mesh_pass.shutdown();
    fbo.destroy();
    shadow_pass.shutdown();
    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

    // 5. Steady-state 0 C++ new / 0 ImGui allocs in EditorApp (Stopped & Playing) + irige_runtime pipeline
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        ImGui::SetAllocatorFunctions(&test_imgui_alloc, &test_imgui_free, nullptr);
        const fs::path hist = fs::temp_directory_path(ec) / "irige_csm_editor_hist.txt";
        fs::remove(hist, ec);

        irige::core::LinearArena arena(16u * 1024u * 1024u);
        irige::core::FrameTimer timer(1.0 / 60.0);
        irige::editor::EditorApp editor;
        IRIGE_CHECK(editor.init(
            gl.window, renderer, irige::rhi::QualityPreset::Medium,
            exe_dir, project_root, false, nullptr, hist, true));

        editor.select_node(editor.scene().sun_node_id());
        editor.scene().swarm().entity_count = 10000u;
        editor.scene().swarm().use_gpu_culling = true;
        editor.scene().sun().debug_cascades = true;
        editor.respawn_swarm();

        for (int i = 0; i < 4; ++i) {
            editor.tick_and_render(arena, timer);
        }
        IRIGE_CHECK(editor.last_draw_calls() == 17u);
        if (verify_editor_zero_alloc(editor, arena, timer) != 0) return 1;
        editor.enter_play_mode();
        editor.tick_and_render(arena, timer);
        if (verify_editor_zero_alloc(editor, arena, timer) != 0) return 1;
        editor.stop_play_mode();
        editor.shutdown();
        fs::remove(hist, ec);
    }

    {
        auto pipe = std::make_unique<irige::rhi::RenderPipeline>();
        irige::rhi::RenderPipelineInitDesc pdesc{
            nullptr, glfwGetProcAddress, exe_dir, project_root, project_root,
            960, 540,
            irige::rhi::shadow_resolution_for_preset(irige::rhi::QualityPreset::High),
            irige::rhi::shadow_pcf_radius_for_preset(irige::rhi::QualityPreset::High),
            false,
            irige::rhi::make_texture_budget_for_preset(irige::rhi::QualityPreset::High),
            nullptr, nullptr};
        IRIGE_CHECK(pipe->init(pdesc));

        auto rt = std::make_unique<irige::runtime::EngineRuntime>();
        irige::runtime::RuntimeHooks hooks{};
        hooks.force_null_audio = true;
        pipe->fill_runtime_hooks(hooks);
        IRIGE_CHECK(rt->init(exe_dir, project_root, project_root, irige::rhi::QualityPreset::High, hooks));
        pipe->register_services(rt->service_registry());
        rt->setup_starter_scene();
        rt->enter_play_mode();

        irige::core::LinearArena arena(8u * 1024u * 1024u);
        irige::core::FrameTimer timer(1.0 / 60.0);
        irige::runtime::RuntimeControlInput ctrl{};
        for (int i = 0; i < 3; ++i) {
            timer.tick();
            arena.reset();
            rt->step(timer, ctrl, nullptr);
            (void)pipe->render_backbuffer(*rt, arena, 320, 240, nullptr);
        }

        g_cpp_new_allocs.store(0, std::memory_order_relaxed);
        g_track_allocs.store(true, std::memory_order_relaxed);
        irige::rhi::RenderStats st{};
        for (int i = 0; i < 5; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            timer.tick();
            arena.reset();
            rt->step(timer, ctrl, nullptr);
            st = pipe->render_backbuffer(*rt, arena, 320, 240, nullptr);
        }
        g_track_allocs.store(false, std::memory_order_relaxed);
        IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);
        IRIGE_CHECK(st.draw_calls == 17u);

        rt->shutdown();
        pipe->shutdown();
    }

    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);
    std::cout << "[PASS] test_csm_sky_ibl_gpu\n";
    return 0;
}

}  // namespace irige::tests
