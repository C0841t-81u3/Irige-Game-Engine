#include "rhi/mesh_pass.hpp"

#include <cmath>
#include <glm/gtc/type_ptr.hpp>

#include "rhi/gl_loader.hpp"
#include "rhi/shader_utils.hpp"

namespace irige::rhi {

MeshPass::~MeshPass() {
    shutdown();
}

bool MeshPass::init(const std::string& vert_shader_path, const std::string& frag_shader_path) {
    if (!gl::GetUniformLocation || !gl::ProgramUniformMatrix4fv || !gl::ProgramUniformMatrix3fv ||
        !gl::ProgramUniform4fv || !gl::ProgramUniform3fv || !gl::ProgramUniform1f ||
        !gl::ProgramUniform1i || !gl::BindTextureUnit || !gl::BindVertexArray || !gl::DrawElements) {
        return false;
    }

    shutdown();

    program_ = build_gl_program_from_files(vert_shader_path, frag_shader_path);
    if (!program_) {
        return false;
    }

    constexpr std::uint8_t kWhitePx[4]  = {255, 255, 255, 255};
    constexpr std::uint8_t kNormalPx[4] = {128, 128, 255, 255};
    constexpr std::uint8_t kMrPx[4]     = {255, 255, 255, 255};

    if (!default_white_.create_rgba8(1, 1, kWhitePx, true, false) ||
        !default_normal_.create_rgba8(1, 1, kNormalPx, false, false) ||
        !default_mr_.create_rgba8(1, 1, kMrPx, false, false)) {
        shutdown();
        return false;
    }

    u_view_proj_       = gl::GetUniformLocation(program_, "uViewProj");
    u_model_           = gl::GetUniformLocation(program_, "uModel");
    u_normal_matrix_   = gl::GetUniformLocation(program_, "uNormalMatrix");
    u_light_view_proj_ = gl::GetUniformLocation(program_, "uLightViewProj");
    u_albedo_map_      = gl::GetUniformLocation(program_, "uAlbedoMap");
    u_normal_map_      = gl::GetUniformLocation(program_, "uNormalMap");
    u_mr_map_          = gl::GetUniformLocation(program_, "uMetallicRoughnessMap");
    u_shadow_map_      = gl::GetUniformLocation(program_, "uShadowMap");
    u_camera_pos_      = gl::GetUniformLocation(program_, "uCameraPos");
    u_sun_dir_         = gl::GetUniformLocation(program_, "uSunDir");
    u_sun_color_       = gl::GetUniformLocation(program_, "uSunColor");
    u_fog_density_     = gl::GetUniformLocation(program_, "uFogDensity");
    u_shadow_enabled_  = gl::GetUniformLocation(program_, "uShadowEnabled");
    u_shadow_bias_     = gl::GetUniformLocation(program_, "uShadowBias");
    u_albedo_tint_     = gl::GetUniformLocation(program_, "uAlbedoTint");
    u_metallic_factor_ = gl::GetUniformLocation(program_, "uMetallicFactor");
    u_roughness_factor_= gl::GetUniformLocation(program_, "uRoughnessFactor");
    return true;
}

void MeshPass::shutdown() noexcept {
    default_white_.destroy();
    default_normal_.destroy();
    default_mr_.destroy();
    if (program_ && gl::DeleteProgram) {
        gl::DeleteProgram(program_);
        program_ = 0;
    }
}

std::uint32_t MeshPass::draw_model(
    const FrameUniforms& frame,
    const assets::GpuMeshModel& model,
    const glm::mat4& model_matrix,
    const glm::vec3& albedo_tint,
    float metallic_scale,
    float roughness_scale) const noexcept {
    if (!is_valid() || !model.is_valid()) {
        return 0u;
    }

    const glm::mat3 upper(model_matrix);
    const float det = glm::determinant(upper);
    const glm::mat3 normal_mat = (std::abs(det) > 1e-6f)
        ? glm::transpose(glm::inverse(upper))
        : glm::mat3{1.0f};

    gl::ProgramUniformMatrix4fv(program_, u_view_proj_, 1, GL_FALSE, glm::value_ptr(frame.view_proj));
    gl::ProgramUniformMatrix4fv(program_, u_model_, 1, GL_FALSE, glm::value_ptr(model_matrix));
    gl::ProgramUniformMatrix3fv(program_, u_normal_matrix_, 1, GL_FALSE, glm::value_ptr(normal_mat));
    if (u_light_view_proj_ >= 0) {
        gl::ProgramUniformMatrix4fv(program_, u_light_view_proj_, 1, GL_FALSE, glm::value_ptr(frame.light_view_proj));
    }

    gl::ProgramUniform1i(program_, u_albedo_map_, 0);
    gl::ProgramUniform1i(program_, u_normal_map_, 1);
    gl::ProgramUniform1i(program_, u_mr_map_, 2);
    if (u_shadow_map_ >= 0) {
        gl::ProgramUniform1i(program_, u_shadow_map_, 3);
    }
    if (frame.shadow_map_texture != 0) {
        gl::BindTextureUnit(3, frame.shadow_map_texture);
    }

    gl::ProgramUniform3fv(program_, u_camera_pos_, 1, glm::value_ptr(frame.camera_pos));
    gl::ProgramUniform3fv(program_, u_sun_dir_, 1, glm::value_ptr(frame.sun_dir));
    gl::ProgramUniform3fv(program_, u_sun_color_, 1, glm::value_ptr(frame.sun_color));
    gl::ProgramUniform1f(program_, u_fog_density_, frame.fog_density);
    if (u_shadow_enabled_ >= 0) {
        const float enabled = (frame.shadow_map_texture != 0 && frame.shadow_enabled > 0.5f) ? 1.0f : 0.0f;
        gl::ProgramUniform1f(program_, u_shadow_enabled_, enabled);
    }
    if (u_shadow_bias_ >= 0) {
        gl::ProgramUniform1f(program_, u_shadow_bias_, frame.shadow_bias);
    }

    gl::UseProgram(program_);
    std::uint32_t draws = 0u;
    for (const auto& prim : model.primitives) {
        if (!prim.vao || prim.index_count == 0) {
            continue;
        }

        const auto bind_or_default = [&](int tex_idx, const Texture2D& fallback, std::uint32_t unit) {
            if (tex_idx >= 0 && static_cast<std::size_t>(tex_idx) < model.textures.size() &&
                model.textures[static_cast<std::size_t>(tex_idx)].is_valid()) {
                model.textures[static_cast<std::size_t>(tex_idx)].bind(unit);
            } else {
                fallback.bind(unit);
            }
        };

        bind_or_default(prim.albedo_tex, default_white_, 0);
        bind_or_default(prim.normal_tex, default_normal_, 1);
        bind_or_default(prim.metallic_roughness_tex, default_mr_, 2);

        const glm::vec4 tint = prim.base_color_factor * glm::vec4{albedo_tint, 1.0f};
        gl::ProgramUniform4fv(program_, u_albedo_tint_, 1, glm::value_ptr(tint));
        gl::ProgramUniform1f(program_, u_metallic_factor_, prim.metallic_factor * metallic_scale);
        gl::ProgramUniform1f(program_, u_roughness_factor_, prim.roughness_factor * roughness_scale);

        gl::BindVertexArray(prim.vao);
        gl::DrawElements(GL_TRIANGLES, static_cast<GLsizei>(prim.index_count), GL_UNSIGNED_INT, nullptr);
        ++draws;
    }

    gl::BindVertexArray(0);
    gl::UseProgram(0);
    return draws;
}

}  // namespace irige::rhi
