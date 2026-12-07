#include "rhi/shadow_pass.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "rhi/gl_loader.hpp"
#include "rhi/shader_utils.hpp"

namespace irige::rhi {

namespace {

int sanitize_shadow_resolution(int res) noexcept {
    if (res <= 1024) return 1024;
    if (res <= 2048) return 2048;
    return 4096;
}

glm::mat4 build_snapped_light_view_proj(
    const glm::vec3& sun_dir,
    const glm::vec3& focus_center,
    float ortho_radius,
    int resolution) noexcept {
    const float radius = std::clamp(ortho_radius, 4.0f, 800.0f);
    const float sun_len = glm::length(sun_dir);
    const glm::vec3 dir = (sun_len > 1e-5f)
        ? (sun_dir / sun_len)
        : glm::normalize(glm::vec3{0.55f, 0.45f, 0.35f});
    const glm::vec3 up = (std::abs(dir.y) > 0.98f)
        ? glm::vec3{0.0f, 0.0f, 1.0f}
        : glm::vec3{0.0f, 1.0f, 0.0f};

    const glm::mat4 rot_view = glm::lookAt(glm::vec3{0.0f}, -dir, up);
    glm::vec3 light_center = glm::vec3(rot_view * glm::vec4(focus_center, 1.0f));

    // Texel-snap light-space coordinates so sub-texel camera motion produces zero shadow swimming
    const float texel_world = (2.0f * radius) / static_cast<float>(std::max(resolution, 1));
    light_center.x = std::round(light_center.x / texel_world) * texel_world;
    light_center.y = std::round(light_center.y / texel_world) * texel_world;
    light_center.z = std::round(light_center.z / texel_world) * texel_world;

    const glm::mat4 snapped_view = glm::translate(glm::mat4{1.0f}, -light_center) * rot_view;
    const float depth_half = std::max(320.0f, radius * 2.5f);
    const glm::mat4 light_proj = glm::ortho(-radius, radius, -radius, radius, -depth_half, depth_half);
    return light_proj * snapped_view;
}

}  // namespace

ShadowPass::~ShadowPass() {
    shutdown();
}

bool ShadowPass::init(const ShadowShaderPaths& paths, int resolution) {
    if (!gl::CreateFramebuffers || !gl::CreateTextures || !gl::TextureStorage3D ||
        !gl::TextureParameteri || !gl::TextureParameterfv || !gl::NamedFramebufferTextureLayer ||
        !gl::NamedFramebufferDrawBuffer || !gl::NamedFramebufferReadBuffer ||
        !gl::CheckNamedFramebufferStatus || !gl::ColorMask || !gl::PolygonOffset) {
        return false;
    }

    shutdown();

    terrain_prog_ = build_gl_program_from_files(paths.terrain_vert, paths.terrain_frag);
    instanced_prog_ = build_gl_program_from_files(paths.instanced_vert, paths.instanced_frag);
    mesh_prog_ = build_gl_program_from_files(paths.mesh_vert, paths.mesh_frag);

    if (!terrain_prog_ || !instanced_prog_ || !mesh_prog_) {
        shutdown();
        return false;
    }

    u_terrain_lvp_   = gl::GetUniformLocation(terrain_prog_, "uLightViewProj");
    u_terrain_model_ = gl::GetUniformLocation(terrain_prog_, "uModel");
    u_instanced_lvp_ = gl::GetUniformLocation(instanced_prog_, "uLightViewProj");
    u_mesh_lvp_      = gl::GetUniformLocation(mesh_prog_, "uLightViewProj");
    u_mesh_model_    = gl::GetUniformLocation(mesh_prog_, "uModel");

    if (!paths.skinned_mesh_vert.empty()) {
        skinned_mesh_prog_ = build_gl_program_from_files(paths.skinned_mesh_vert, paths.mesh_frag);
        if (!skinned_mesh_prog_ || !fallback_bones_.init()) {
            shutdown();
            return false;
        }
        u_skinned_lvp_   = gl::GetUniformLocation(skinned_mesh_prog_, "uLightViewProj");
        u_skinned_model_ = gl::GetUniformLocation(skinned_mesh_prog_, "uModel");
    }

    if (!create_framebuffer(sanitize_shadow_resolution(resolution))) {
        shutdown();
        return false;
    }
    return true;
}

bool ShadowPass::create_framebuffer(int resolution) noexcept {
    destroy_framebuffer();

    gl::CreateTextures(GL_TEXTURE_2D_ARRAY, 1, &depth_texture_);
    gl::TextureStorage3D(
        depth_texture_,
        1,
        GL_DEPTH_COMPONENT24,
        resolution,
        resolution,
        static_cast<GLsizei>(kCascadeCount));
    gl::TextureParameteri(depth_texture_, GL_TEXTURE_MIN_FILTER, static_cast<GLint>(GL_LINEAR));
    gl::TextureParameteri(depth_texture_, GL_TEXTURE_MAG_FILTER, static_cast<GLint>(GL_LINEAR));
    gl::TextureParameteri(depth_texture_, GL_TEXTURE_WRAP_S, static_cast<GLint>(GL_CLAMP_TO_BORDER));
    gl::TextureParameteri(depth_texture_, GL_TEXTURE_WRAP_T, static_cast<GLint>(GL_CLAMP_TO_BORDER));
    constexpr float kBorderWhite[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    gl::TextureParameterfv(depth_texture_, GL_TEXTURE_BORDER_COLOR, kBorderWhite);
    gl::TextureParameteri(
        depth_texture_, GL_TEXTURE_COMPARE_MODE, static_cast<GLint>(GL_COMPARE_REF_TO_TEXTURE));
    gl::TextureParameteri(
        depth_texture_, GL_TEXTURE_COMPARE_FUNC, static_cast<GLint>(GL_LEQUAL));

    gl::CreateFramebuffers(static_cast<GLsizei>(kCascadeCount), cascade_fbos_.data());
    for (std::size_t i = 0; i < kCascadeCount; ++i) {
        gl::NamedFramebufferTextureLayer(
            cascade_fbos_[i],
            GL_DEPTH_ATTACHMENT,
            depth_texture_,
            0,
            static_cast<GLint>(i));
        gl::NamedFramebufferDrawBuffer(cascade_fbos_[i], GL_NONE);
        gl::NamedFramebufferReadBuffer(cascade_fbos_[i], GL_NONE);

        const GLenum status = gl::CheckNamedFramebufferStatus(cascade_fbos_[i], GL_FRAMEBUFFER);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            std::cerr << "[RHI/GL] Shadow cascade FBO " << i << " incomplete: 0x"
                      << std::hex << status << std::dec << "\n";
            destroy_framebuffer();
            return false;
        }
    }

    resolution_ = resolution;
    return true;
}

void ShadowPass::destroy_framebuffer() noexcept {
    for (std::uint32_t& fbo : cascade_fbos_) {
        if (fbo && gl::DeleteFramebuffers) {
            gl::DeleteFramebuffers(1, &fbo);
            fbo = 0;
        }
    }
    if (depth_texture_ && gl::DeleteTextures) {
        gl::DeleteTextures(1, &depth_texture_);
        depth_texture_ = 0;
    }
}

bool ShadowPass::resize(int resolution) noexcept {
    const int safe_res = sanitize_shadow_resolution(resolution);
    if (cascade_fbos_[0] != 0 && depth_texture_ != 0 && safe_res == resolution_) {
        return true;
    }
    return create_framebuffer(safe_res);
}

void ShadowPass::shutdown() noexcept {
    fallback_bones_.shutdown();
    destroy_framebuffer();
    auto del_prog = [](std::uint32_t& p) noexcept {
        if (p && gl::DeleteProgram) {
            gl::DeleteProgram(p);
            p = 0;
        }
    };
    del_prog(terrain_prog_);
    del_prog(instanced_prog_);
    del_prog(mesh_prog_);
    del_prog(skinned_mesh_prog_);
}

glm::mat4 ShadowPass::compute_light_view_proj(
    const glm::vec3& sun_dir,
    const glm::vec3& focus_center,
    float ortho_radius) const noexcept {
    return build_snapped_light_view_proj(sun_dir, focus_center, ortho_radius, resolution_);
}

ShadowPass::CascadeData ShadowPass::compute_cascade_splits_and_matrices(
    const glm::vec3& sun_dir,
    const glm::mat4& camera_view,
    float fov_deg,
    float aspect_ratio,
    float near_plane,
    float far_plane,
    float lambda) const noexcept {
    CascadeData out{};
    const float safe_near = std::max(0.05f, near_plane);
    const float safe_far = std::max(safe_near + 10.0f, far_plane);
    const float safe_lambda = std::clamp(lambda, 0.0f, 1.0f);
    const float tan_half_fov = std::tan(glm::radians(std::clamp(fov_deg, 15.0f, 120.0f)) * 0.5f);
    const float safe_aspect = (aspect_ratio > 0.01f) ? aspect_ratio : 1.0f;
    const glm::mat4 inv_cam_view = glm::inverse(camera_view);

    for (std::size_t c = 0; c < kCascadeCount; ++c) {
        const float p = static_cast<float>(c + 1u) / static_cast<float>(kCascadeCount);
        const float log_split = safe_near * std::pow(safe_far / safe_near, p);
        const float uni_split = safe_near + (safe_far - safe_near) * p;
        out.split_depths[c] = safe_lambda * log_split + (1.0f - safe_lambda) * uni_split;
    }

    for (std::size_t c = 0; c < kCascadeCount; ++c) {
        const float prev_split = (c == 0u) ? safe_near : out.split_depths[c - 1u];
        // Extend slice near slightly into previous cascade so 15% border-blending never samples out of bounds
        const float slice_near = (c == 0u) ? safe_near : std::max(safe_near, prev_split * 0.85f);
        const float slice_far = out.split_depths[c];

        // Compute bounding sphere strictly in view space so camera rotation never alters texel_world
        const float far_y = slice_far * tan_half_fov;
        const float far_x = far_y * safe_aspect;
        const float half_z = 0.5f * (slice_far - slice_near);
        const float sphere_radius = std::sqrt(far_x * far_x + far_y * far_y + half_z * half_z);
        const float ortho_radius = std::clamp(sphere_radius, 8.0f, 800.0f);

        const float center_view_z = -0.5f * (slice_near + slice_far);
        const glm::vec3 world_center = glm::vec3(inv_cam_view * glm::vec4{0.0f, 0.0f, center_view_z, 1.0f});

        out.ortho_radii[c] = ortho_radius;
        out.focus_centers[c] = world_center;
        out.light_view_projs[c] = build_snapped_light_view_proj(
            sun_dir, world_center, ortho_radius, resolution_);
    }
    return out;
}

void ShadowPass::begin_cascade(std::size_t cascade_idx, const glm::mat4& light_view_proj) noexcept {
    if (!is_valid() || cascade_idx >= kCascadeCount) {
        return;
    }
    current_lvp_ = light_view_proj;
    gl::BindFramebuffer(GL_FRAMEBUFFER, cascade_fbos_[cascade_idx]);
    gl::Viewport(0, 0, resolution_, resolution_);
    gl::Enable(GL_DEPTH_TEST);
    if (gl::DepthFunc) {
        gl::DepthFunc(GL_LESS);
    }
    if (gl::DepthMask) {
        gl::DepthMask(GL_TRUE);
    }
    gl::Enable(GL_CULL_FACE);
    gl::CullFace(GL_BACK);
    gl::FrontFace(GL_CCW);
    gl::Disable(GL_BLEND);
    gl::Disable(GL_SCISSOR_TEST);
    gl::PolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    gl::Enable(GL_POLYGON_OFFSET_FILL);
    gl::PolygonOffset(2.0f, 4.0f);
    gl::ColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    gl::Clear(GL_DEPTH_BUFFER_BIT);
}

void ShadowPass::draw_terrain(IRenderer& renderer, const glm::mat4& model_matrix) const noexcept {
    if (!is_valid()) {
        return;
    }
    gl::ProgramUniformMatrix4fv(terrain_prog_, u_terrain_lvp_, 1, GL_FALSE, glm::value_ptr(current_lvp_));
    gl::ProgramUniformMatrix4fv(terrain_prog_, u_terrain_model_, 1, GL_FALSE, glm::value_ptr(model_matrix));
    gl::UseProgram(terrain_prog_);
    renderer.draw_terrain_geometry();
    gl::UseProgram(0);
}

std::uint32_t ShadowPass::draw_instanced(
    InstancedPass& instanced_pass,
    const MeshLibrary& meshes,
    std::span<const IrigeInstanceData> shadow_instances,
    std::span<const IrigeDrawBucket> buckets,
    std::span<DrawElementsIndirectCommand> cmd_scratch) const noexcept {
    if (!is_valid()) {
        return 0u;
    }
    const std::size_t active_cmds = instanced_pass.upload_batch(meshes, shadow_instances, buckets, cmd_scratch);
    if (active_cmds == 0) {
        return 0u;
    }
    gl::ProgramUniformMatrix4fv(instanced_prog_, u_instanced_lvp_, 1, GL_FALSE, glm::value_ptr(current_lvp_));
    gl::UseProgram(instanced_prog_);
    instanced_pass.dispatch_indirect(meshes, active_cmds);
    gl::UseProgram(0);
    return 1u;
}

std::uint32_t ShadowPass::draw_instanced_external_indirect(
    InstancedPass& instanced_pass,
    const MeshLibrary& meshes,
    std::uint32_t ssbo_buf,
    std::size_t ssbo_offset,
    std::size_t ssbo_size,
    std::uint32_t indirect_buf,
    std::size_t indirect_offset,
    std::size_t cmd_count) const noexcept {
    if (!is_valid() || cmd_count == 0u || ssbo_buf == 0u || indirect_buf == 0u || ssbo_size == 0u) {
        return 0u;
    }
    gl::ProgramUniformMatrix4fv(instanced_prog_, u_instanced_lvp_, 1, GL_FALSE, glm::value_ptr(current_lvp_));
    gl::UseProgram(instanced_prog_);
    instanced_pass.dispatch_external_indirect(
        meshes,
        ssbo_buf,
        ssbo_offset,
        ssbo_size,
        indirect_buf,
        indirect_offset,
        cmd_count);
    gl::UseProgram(0);
    return 1u;
}

std::uint32_t ShadowPass::draw_instanced_submesh(
    InstancedPass& instanced_pass,
    const MeshLibrary& meshes,
    std::uint32_t submesh_idx,
    std::span<const IrigeInstanceData> instances,
    std::span<DrawElementsIndirectCommand> cmd_scratch) const noexcept {
    if (instances.empty() || submesh_idx >= InstancedPass::kMeshBuckets) {
        return 0u;
    }
    std::array<IrigeDrawBucket, InstancedPass::kMeshBuckets> buckets{};
    const std::uint32_t clamped = static_cast<std::uint32_t>(
        std::min(instances.size(), InstancedPass::kMaxInstances));
    buckets[submesh_idx] = IrigeDrawBucket{0u, clamped};
    return draw_instanced(instanced_pass, meshes, instances.subspan(0u, clamped), buckets, cmd_scratch);
}

std::uint32_t ShadowPass::draw_model(
    const assets::GpuMeshModel& model,
    const glm::mat4& model_matrix,
    BonePaletteBuffer* bone_palette,
    std::span<const glm::mat4> skin_matrices) const noexcept {
    if (!is_valid() || !model.is_valid()) {
        return 0u;
    }

    bool static_bound = false;
    bool skinned_bound = false;
    bool bones_uploaded = false;
    std::uint32_t active_prog = 0u;
    std::uint32_t draws = 0u;

    for (const auto& prim : model.primitives) {
        if (!prim.vao || prim.index_count == 0) {
            continue;
        }
        const bool use_skinned = prim.skinned && skinned_mesh_prog_ != 0u;
        const std::uint32_t prog = use_skinned ? skinned_mesh_prog_ : mesh_prog_;

        if (use_skinned) {
            if (!bones_uploaded) {
                BonePaletteBuffer* target_buf = bone_palette ? bone_palette : &fallback_bones_;
                if (!target_buf || !target_buf->upload_and_bind(skin_matrices)) {
                    continue;
                }
                bones_uploaded = true;
            }
            if (!skinned_bound) {
                gl::ProgramUniformMatrix4fv(
                    skinned_mesh_prog_, u_skinned_lvp_, 1, GL_FALSE, glm::value_ptr(current_lvp_));
                gl::ProgramUniformMatrix4fv(
                    skinned_mesh_prog_, u_skinned_model_, 1, GL_FALSE, glm::value_ptr(model_matrix));
                skinned_bound = true;
            }
        } else if (!static_bound) {
            gl::ProgramUniformMatrix4fv(mesh_prog_, u_mesh_lvp_, 1, GL_FALSE, glm::value_ptr(current_lvp_));
            gl::ProgramUniformMatrix4fv(mesh_prog_, u_mesh_model_, 1, GL_FALSE, glm::value_ptr(model_matrix));
            static_bound = true;
        }

        if (active_prog != prog) {
            gl::UseProgram(prog);
            active_prog = prog;
        }
        gl::BindVertexArray(prim.vao);
        gl::DrawElements(GL_TRIANGLES, static_cast<GLsizei>(prim.index_count), GL_UNSIGNED_INT, nullptr);
        ++draws;
    }
    gl::BindVertexArray(0);
    gl::UseProgram(0);
    return draws;
}

void ShadowPass::end() noexcept {
    gl::ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl::Disable(GL_POLYGON_OFFSET_FILL);
    if (gl::BindFramebuffer) {
        gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
    }
}

}  // namespace irige::rhi
