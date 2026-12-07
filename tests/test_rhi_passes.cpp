#include "tests/test_harness.hpp"

#include <array>
#include <fstream>
#include <string>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "animation/animation_player.hpp"
#include "assets/gltf_importer.hpp"
#include "irige/c_api.h"
#include "rhi/bone_palette_buffer.hpp"
#include "rhi/framebuffer.hpp"
#include "rhi/gl_loader.hpp"
#include "rhi/instanced_pass.hpp"
#include "rhi/mesh_library.hpp"
#include "rhi/mesh_pass.hpp"
#include "rhi/shadow_pass.hpp"
#include "scene/camera.hpp"
#include "world/terrain.hpp"

namespace irige::tests {

int test_rhi_passes(const std::filesystem::path& project_root, GlTestContext& gl) {
    if (!gl.available || !gl.renderer) {
        std::cout << "[SKIP] test_rhi_passes\n";
        return 0;
    }

    irige::rhi::IRenderer* renderer = gl.renderer.get();
    const auto cfg = irige::world::make_highland_config(irige::rhi::QualityPreset::Low, 1337u);
    const auto mesh = irige::world::generate_highland_terrain(cfg);
    renderer->upload_terrain(mesh.as_view());
    IRIGE_CHECK(renderer->triangle_count() == (cfg.grid_size - 1) * (cfg.grid_size - 1) * 2u);

    while (irige::rhi::gl::GetError() != GL_NO_ERROR) {}

    irige::rhi::Framebuffer fbo;
    IRIGE_CHECK(fbo.create(320, 180));
    IRIGE_CHECK(fbo.is_valid());
    IRIGE_CHECK(fbo.width() == 320 && fbo.height() == 180);
    IRIGE_CHECK(fbo.vram_bytes() == static_cast<std::size_t>(320) * 180u * 8u);
    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

    IRIGE_CHECK(fbo.resize(0, -10));
    IRIGE_CHECK(fbo.is_valid());
    IRIGE_CHECK(fbo.width() == 1 && fbo.height() == 1);
    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

    IRIGE_CHECK(fbo.resize(256, 256));
    IRIGE_CHECK(fbo.width() == 256 && fbo.height() == 256);

    irige::scene::Camera cam;
    irige::rhi::FrameUniforms frame{};
    frame.view_proj = cam.projection_matrix(1.0f) * cam.view_matrix();
    frame.camera_pos = cam.position;

    fbo.bind();
    renderer->resize(256, 256);
    renderer->begin_frame();
    renderer->draw_terrain(frame);

    std::vector<unsigned char> pixels(256u * 256u * 4u, 0);
    irige::rhi::gl::ReadPixels(0, 0, 256, 256, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    fbo.unbind();
    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

    const auto pixel_at = [&](int x, int y) {
        const std::size_t idx = (static_cast<std::size_t>(y) * 256u + static_cast<std::size_t>(x)) * 4u;
        return glm::ivec3{pixels[idx], pixels[idx + 1], pixels[idx + 2]};
    };
    IRIGE_CHECK(pixel_at(128, 245) != glm::ivec3(0));
    IRIGE_CHECK(pixel_at(128, 30) != glm::ivec3(0));
    IRIGE_CHECK(pixel_at(128, 245) != pixel_at(128, 30));

    irige::rhi::MeshLibrary mesh_lib;
    IRIGE_CHECK(mesh_lib.create());
    IRIGE_CHECK(mesh_lib.is_valid());
    IRIGE_CHECK(mesh_lib.total_triangles() > 50u);

    irige::rhi::InstancedPass inst_pass;
    IRIGE_CHECK(inst_pass.init(
        (project_root / "shaders" / "pbr_instanced.vert").string(),
        (project_root / "shaders" / "pbr_instanced.frag").string()));
    IRIGE_CHECK(inst_pass.is_valid());

    std::array<IrigeInstanceData, 3> direct_instances{};
    for (std::size_t i = 0; i < 3; ++i) {
        const float x_off = (static_cast<float>(i) - 1.0f) * 2.2f;
        direct_instances[i] = IrigeInstanceData{
            {
                1.2f, 0.0f, 0.0f, 0.0f,
                0.0f, 1.2f, 0.0f, 0.0f,
                0.0f, 0.0f, 1.2f, 0.0f,
                x_off, 0.0f, 0.0f, 1.0f,
            },
            {0.92f, 0.25f, 0.15f, 0.35f},
        };
    }
    const std::array<IrigeDrawBucket, 3> direct_buckets{{{0u, 1u}, {1u, 1u}, {2u, 1u}}};
    std::array<irige::rhi::DrawElementsIndirectCommand, 3> direct_cmds{};

    irige::scene::Camera inst_cam;
    inst_cam.position = glm::vec3{0.0f, 1.2f, 6.0f};
    inst_cam.yaw_deg = -90.0f;
    inst_cam.pitch_deg = 0.0f;
    irige::rhi::FrameUniforms inst_frame{};
    inst_frame.view_proj = inst_cam.projection_matrix(1.0f) * inst_cam.view_matrix();
    inst_frame.camera_pos = inst_cam.position;

    fbo.bind();
    renderer->resize(256, 256);
    renderer->begin_frame();
    IRIGE_CHECK(inst_pass.render(inst_frame, mesh_lib, direct_instances, direct_buckets, direct_cmds) == 1u);
    irige::rhi::gl::ReadPixels(0, 0, 256, 256, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    fbo.unbind();
    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);
    IRIGE_CHECK(pixel_at(128, 128) != pixel_at(128, 250));

    // Triple-buffered Ring SSBO + Ring Indirect Command Buffer checks
    {
        inst_pass.begin_frame();
        const std::size_t frame_a = inst_pass.ring_frame();
        const std::size_t align = inst_pass.ssbo_offset_alignment();
        IRIGE_CHECK(align >= 256u);

        const std::size_t cmds0 = inst_pass.upload_batch(mesh_lib, direct_instances, direct_buckets, direct_cmds);
        const std::size_t off0 = inst_pass.current_ssbo_offset();
        const std::size_t ind0 = inst_pass.current_indirect_offset();
        IRIGE_CHECK(cmds0 == 3u && (off0 % align == 0u));

        const std::size_t cmds1 = inst_pass.upload_batch(mesh_lib, direct_instances, direct_buckets, direct_cmds);
        const std::size_t off1 = inst_pass.current_ssbo_offset();
        const std::size_t ind1 = inst_pass.current_indirect_offset();
        IRIGE_CHECK(cmds1 == 3u && off1 > off0 && (off1 % align == 0u) && ind1 > ind0);

        const std::size_t cmds2 = inst_pass.upload_batch(mesh_lib, direct_instances, direct_buckets, direct_cmds);
        const std::size_t off2 = inst_pass.current_ssbo_offset();
        const std::size_t ind2 = inst_pass.current_indirect_offset();
        IRIGE_CHECK(cmds2 == 3u && off2 > off1 && (off2 % align == 0u) && ind2 > ind1);

        const std::size_t cmds3 = inst_pass.upload_batch(mesh_lib, direct_instances, direct_buckets, direct_cmds);
        const std::size_t off3 = inst_pass.current_ssbo_offset();
        IRIGE_CHECK(cmds3 == 3u && off3 > off2 && (off3 % align == 0u));

        fbo.bind();
        renderer->resize(256, 256);
        renderer->begin_frame();
        IRIGE_CHECK(inst_pass.render(inst_frame, mesh_lib, direct_instances, direct_buckets, direct_cmds) == 1u);
        IRIGE_CHECK(inst_pass.current_ssbo_offset() > off3);
        fbo.unbind();
        IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

        inst_pass.begin_frame();
        const std::size_t frame_b = inst_pass.ring_frame();
        IRIGE_CHECK(frame_b != frame_a);
        inst_pass.begin_frame();
        const std::size_t frame_c = inst_pass.ring_frame();
        IRIGE_CHECK(frame_c != frame_a && frame_c != frame_b);
        inst_pass.begin_frame();
        IRIGE_CHECK(inst_pass.ring_frame() == frame_a);
    }

    // glTF GPU import + corrupt/missing error handling
    irige::assets::GpuMeshModel sample_model;
    std::string import_err;
    IRIGE_CHECK(irige::assets::GltfImporter::load(
        project_root / "assets" / "models" / "sample_pillar.glb", sample_model, import_err));
    IRIGE_CHECK(sample_model.is_valid() && sample_model.primitives.size() == 1u);
    IRIGE_CHECK(sample_model.total_triangles == 32u && sample_model.textures.size() == 3u);
    IRIGE_CHECK(sample_model.aabb_max.y > 3.0f);

    irige::assets::GpuMeshModel bad_model;
    IRIGE_CHECK(!irige::assets::GltfImporter::load(
        project_root / "assets" / "models" / "missing_nonexistent.glb", bad_model, import_err));
    IRIGE_CHECK(!import_err.empty());

    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path corrupt_glb = fs::temp_directory_path(ec) / "irige_corrupt_test.glb";
    {
        std::ofstream ofs(corrupt_glb, std::ios::binary);
        ofs << "not_a_valid_glb_header_0000";
    }
    IRIGE_CHECK(!irige::assets::GltfImporter::load(corrupt_glb, bad_model, import_err));
    fs::remove(corrupt_glb, ec);

    // ShadowPass + MeshPass real-time PCF shadows
    irige::rhi::ShadowPass shadow_pass;
    const irige::rhi::ShadowShaderPaths shadow_paths{
        (project_root / "shaders" / "shadow_terrain.vert").string(),
        (project_root / "shaders" / "shadow_terrain.frag").string(),
        (project_root / "shaders" / "shadow_instanced.vert").string(),
        (project_root / "shaders" / "shadow_instanced.frag").string(),
        (project_root / "shaders" / "shadow_mesh.vert").string(),
        (project_root / "shaders" / "shadow_mesh.frag").string(),
    };
    IRIGE_CHECK(shadow_pass.init(shadow_paths, 2048));
    IRIGE_CHECK(shadow_pass.is_valid() && shadow_pass.resolution() == 2048);
    IRIGE_CHECK(shadow_pass.resize(1024) && shadow_pass.resolution() == 1024);
    IRIGE_CHECK(shadow_pass.resize(4096) && shadow_pass.resolution() == 4096);
    IRIGE_CHECK(shadow_pass.resize(2048) && shadow_pass.resolution() == 2048);

    irige::rhi::MeshPass mesh_pass;
    IRIGE_CHECK(mesh_pass.init(
        (project_root / "shaders" / "pbr_mesh.vert").string(),
        (project_root / "shaders" / "pbr_mesh.frag").string()));
    IRIGE_CHECK(mesh_pass.is_valid());

    const std::array<irige::rhi::MeshVertex, 4> flat_verts{{
        {{-24.0f, 0.0f,  24.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
        {{ 24.0f, 0.0f,  24.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
        {{ 24.0f, 0.0f, -24.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
        {{-24.0f, 0.0f, -24.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
    }};
    const std::array<std::uint32_t, 6> flat_indices{{0u, 1u, 2u, 0u, 2u, 3u}};
    renderer->upload_terrain(irige::rhi::MeshDataView{flat_verts, flat_indices});

    const glm::mat4 pillar_model = glm::scale(glm::mat4{1.0f}, glm::vec3{3.0f, 4.0f, 3.0f});
    const glm::vec3 test_sun_dir = glm::normalize(glm::vec3{0.0f, 1.0f, 1.0f});
    const glm::mat4 test_lvp = shadow_pass.compute_light_view_proj(test_sun_dir, glm::vec3{0.0f}, 24.0f);
    shadow_pass.begin(test_lvp);
    shadow_pass.draw_terrain(*renderer, glm::mat4{1.0f});
    IRIGE_CHECK(shadow_pass.draw_model(sample_model, pillar_model) == 1u);
    shadow_pass.end();

    irige::scene::Camera shadow_cam;
    shadow_cam.position = glm::vec3{0.0f, 10.0f, -5.0f};
    shadow_cam.yaw_deg = -90.0f;
    shadow_cam.pitch_deg = -85.0f;

    irige::rhi::FrameUniforms sframe{};
    sframe.view_matrix = shadow_cam.view_matrix();
    sframe.view_proj = shadow_cam.projection_matrix(1.0f) * sframe.view_matrix;
    sframe.inv_view_proj = glm::inverse(sframe.view_proj);
    sframe.model = glm::mat4{1.0f};
    sframe.light_view_projs[0] = test_lvp;
    sframe.cascade_splits = glm::vec3{50.0f, 120.0f, 260.0f};
    sframe.camera_pos = shadow_cam.position;
    sframe.sun_dir = test_sun_dir;
    sframe.sun_color = glm::vec3{3.2f, 2.5f, 1.8f};
    sframe.fog_density = 0.0f;
    sframe.shadow_map_texture = shadow_pass.depth_texture();
    sframe.shadow_bias = 0.0015f;

    auto render_shadow_probe = [&](float shadow_on) -> glm::ivec3 {
        sframe.shadow_enabled = shadow_on;
        fbo.bind();
        renderer->resize(256, 256);
        renderer->begin_frame();
        renderer->draw_terrain(sframe);
        mesh_pass.draw_model(sframe, sample_model, pillar_model, glm::vec3{1.0f}, 1.0f, 1.0f);
        irige::rhi::gl::ReadPixels(128, 128, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        fbo.unbind();
        return glm::ivec3{pixels[0], pixels[1], pixels[2]};
    };
    IRIGE_CHECK(render_shadow_probe(0.0f).r > render_shadow_probe(1.0f).r + 15);
    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

    sample_model.destroy();
    mesh_pass.shutdown();
    shadow_pass.shutdown();

    // GPU Skeletal Skinning + Animated Shadow Map verification
    {
        irige::assets::GpuMeshModel char_model;
        std::string char_err;
        IRIGE_CHECK(irige::assets::GltfImporter::load(
            project_root / "assets" / "models" / "sample_character.glb", char_model, char_err));
        IRIGE_CHECK(char_model.is_valid() && char_model.is_skinned());
        IRIGE_CHECK(char_model.skeleton.bone_count() == 8u && char_model.skeleton.clips.size() == 2u);

        irige::rhi::BonePaletteBuffer bone_buf;
        IRIGE_CHECK(bone_buf.init());

        irige::rhi::ShadowPass sk_shadow;
        irige::rhi::ShadowShaderPaths sk_shadow_paths = shadow_paths;
        sk_shadow_paths.skinned_mesh_vert = (project_root / "shaders" / "shadow_skinned.vert").string();
        IRIGE_CHECK(sk_shadow.init(sk_shadow_paths, 1024));

        irige::rhi::MeshPass sk_mesh;
        IRIGE_CHECK(sk_mesh.init(
            (project_root / "shaders" / "pbr_mesh.vert").string(),
            (project_root / "shaders" / "pbr_skinned.vert").string(),
            (project_root / "shaders" / "pbr_mesh.frag").string()));
        IRIGE_CHECK(sk_mesh.has_skinning());

        irige::animation::AnimationPlayer anim_eval;
        anim_eval.reset_to_bind(&char_model.skeleton);

        const glm::mat4 char_world{1.0f};
        const glm::vec3 sk_sun_dir = glm::normalize(glm::vec3{0.0f, 1.0f, 1.0f});
        const glm::mat4 sk_lvp = sk_shadow.compute_light_view_proj(sk_sun_dir, glm::vec3{0.0f}, 12.0f);

        auto render_skinned_probe = [&](int clip_idx, float time_sec, bool shadow_view) -> std::uint64_t {
            bone_buf.begin_frame();
            anim_eval.play_clip(clip_idx, true);
            anim_eval.set_time(&char_model.skeleton, time_sec);

            sk_shadow.begin(sk_lvp);
            sk_shadow.draw_terrain(*renderer, glm::mat4{1.0f});
            sk_shadow.draw_model(char_model, char_world, &bone_buf, anim_eval.skin_matrices());
            sk_shadow.end();

            irige::scene::Camera probe_cam;
            if (shadow_view) {
                probe_cam.position = glm::vec3{0.0f, 6.0f, -1.6f};
                probe_cam.yaw_deg = -90.0f;
                probe_cam.pitch_deg = -85.0f;
            } else {
                probe_cam.position = glm::vec3{0.0f, 1.1f, 3.6f};
                probe_cam.yaw_deg = -90.0f;
                probe_cam.pitch_deg = -4.0f;
            }

            irige::rhi::FrameUniforms pf{};
            pf.view_matrix = probe_cam.view_matrix();
            pf.view_proj = probe_cam.projection_matrix(1.0f) * pf.view_matrix;
            pf.inv_view_proj = glm::inverse(pf.view_proj);
            pf.model = glm::mat4{1.0f};
            pf.light_view_projs[0] = sk_lvp;
            pf.cascade_splits = glm::vec3{50.0f, 120.0f, 260.0f};
            pf.camera_pos = probe_cam.position;
            pf.sun_dir = sk_sun_dir;
            pf.sun_color = glm::vec3{3.2f, 2.5f, 1.8f};
            pf.fog_density = 0.0f;
            pf.shadow_map_texture = sk_shadow.depth_texture();
            pf.shadow_enabled = 1.0f;
            pf.shadow_bias = 0.0015f;

            fbo.bind();
            renderer->resize(256, 256);
            renderer->begin_frame();
            renderer->draw_terrain(pf);
            sk_mesh.draw_model(
                pf, char_model, char_world, glm::vec3{1.0f}, 1.0f, 1.0f, &bone_buf, anim_eval.skin_matrices());
            std::vector<std::uint8_t> rgba(256u * 256u * 4u, 0u);
            irige::rhi::gl::ReadPixels(0, 0, 256, 256, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
            fbo.unbind();

            std::uint64_t hash = 14695981039346656037ull;
            for (std::size_t i = 0; i < rgba.size(); i += 4u) {
                hash ^= rgba[i];
                hash *= 1099511628211ull;
                hash ^= rgba[i + 1u];
                hash *= 1099511628211ull;
                hash ^= rgba[i + 2u];
                hash *= 1099511628211ull;
            }
            return hash;
        };

        IRIGE_CHECK(render_skinned_probe(0, 0.0f, false) != render_skinned_probe(1, 0.20f, false));
        IRIGE_CHECK(render_skinned_probe(0, 0.0f, true) != render_skinned_probe(1, 0.20f, true));
        IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

        char_model.destroy();
        sk_mesh.shutdown();
        sk_shadow.shutdown();
        bone_buf.shutdown();
    }

    inst_pass.shutdown();
    mesh_lib.destroy();
    fbo.destroy();

    std::cout << "[PASS] test_rhi_passes\n";
    return 0;
}

}  // namespace irige::tests
