#include "rhi/mesh_pass.hpp"

#include <cmath>
#include <glm/gtc/type_ptr.hpp>

#include "rhi/gl_loader.hpp"
#include "rhi/shader_utils.hpp"

namespace irige::rhi {

MeshPass::~MeshPass() {
    shutdown();
}

void MeshPass::query_uniforms(ProgramState& prog) noexcept {
    prog.common            = query_pbr_frame_uniforms(prog.handle);
    prog.u_model           = gl::GetUniformLocation(prog.handle, "uModel");
    prog.u_normal_matrix   = gl::GetUniformLocation(prog.handle, "uNormalMatrix");
    prog.u_albedo_map      = gl::GetUniformLocation(prog.handle, "uAlbedoMap");
    prog.u_normal_map      = gl::GetUniformLocation(prog.handle, "uNormalMap");
    prog.u_mr_map          = gl::GetUniformLocation(prog.handle, "uMetallicRoughnessMap");
    prog.u_albedo_tint     = gl::GetUniformLocation(prog.handle, "uAlbedoTint");
    prog.u_metallic_factor = gl::GetUniformLocation(prog.handle, "uMetallicFactor");
    prog.u_roughness_factor= gl::GetUniformLocation(prog.handle, "uRoughnessFactor");
}

void MeshPass::bind_frame_uniforms(
    const ProgramState& prog,
    const FrameUniforms& frame,
    const glm::mat4& model_matrix,
    const glm::mat3& normal_mat) noexcept {
    bind_pbr_frame_uniforms(prog.handle, prog.common, frame);
    gl::ProgramUniformMatrix4fv(prog.handle, prog.u_model, 1, GL_FALSE, glm::value_ptr(model_matrix));
    gl::ProgramUniformMatrix3fv(prog.handle, prog.u_normal_matrix, 1, GL_FALSE, glm::value_ptr(normal_mat));
    gl::ProgramUniform1i(prog.handle, prog.u_albedo_map, 0);
    gl::ProgramUniform1i(prog.handle, prog.u_normal_map, 1);
    gl::ProgramUniform1i(prog.handle, prog.u_mr_map, 2);
}

bool MeshPass::init(const std::string& vert_shader_path, const std::string& frag_shader_path) {
    return init(vert_shader_path, std::string{}, frag_shader_path);
}

bool MeshPass::init(
    const std::string& static_vert_path,
    const std::string& skinned_vert_path,
    const std::string& frag_path) {
    if (!gl::GetUniformLocation || !gl::ProgramUniformMatrix4fv || !gl::ProgramUniformMatrix3fv ||
        !gl::ProgramUniform4fv || !gl::ProgramUniform3fv || !gl::ProgramUniform1f ||
        !gl::ProgramUniform1i || !gl::BindTextureUnit || !gl::BindVertexArray || !gl::DrawElements) {
        return false;
    }

    shutdown();

    static_prog_.handle = build_gl_program_from_files(static_vert_path, frag_path);
    if (!static_prog_.handle) {
        return false;
    }
    query_uniforms(static_prog_);

    if (!skinned_vert_path.empty()) {
        skinned_prog_.handle = build_gl_program_from_files(skinned_vert_path, frag_path);
        if (!skinned_prog_.handle || !fallback_bones_.init()) {
            shutdown();
            return false;
        }
        query_uniforms(skinned_prog_);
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
    return true;
}

void MeshPass::shutdown() noexcept {
    fallback_bones_.shutdown();
    default_white_.destroy();
    default_normal_.destroy();
    default_mr_.destroy();
    if (skinned_prog_.handle && gl::DeleteProgram) {
        gl::DeleteProgram(skinned_prog_.handle);
    }
    if (static_prog_.handle && gl::DeleteProgram) {
        gl::DeleteProgram(static_prog_.handle);
    }
    static_prog_ = {};
    skinned_prog_ = {};
}

std::uint32_t MeshPass::draw_model(
    const FrameUniforms& frame,
    const assets::GpuMeshModel& model,
    const glm::mat4& model_matrix,
    const glm::vec3& albedo_tint,
    float metallic_scale,
    float roughness_scale,
    BonePaletteBuffer* bone_palette,
    std::span<const glm::mat4> skin_matrices) const noexcept {
    if (!is_valid() || !model.is_valid()) {
        return 0u;
    }

    const glm::mat3 upper(model_matrix);
    const float det = glm::determinant(upper);
    const glm::mat3 normal_mat = (std::abs(det) > 1e-6f)
        ? glm::transpose(glm::inverse(upper))
        : glm::mat3{1.0f};

    bool static_bound = false;
    bool skinned_bound = false;
    bool bones_uploaded = false;
    std::uint32_t active_program = 0u;
    std::uint32_t draws = 0u;

    for (const auto& prim : model.primitives) {
        if (!prim.vao || prim.index_count == 0) {
            continue;
        }

        const bool use_skinned = prim.skinned && skinned_prog_.handle != 0u;
        const ProgramState& prog = use_skinned ? skinned_prog_ : static_prog_;

        if (use_skinned && !bones_uploaded) {
            BonePaletteBuffer* target_buf = bone_palette ? bone_palette : &fallback_bones_;
            if (!target_buf || !target_buf->upload_and_bind(skin_matrices)) {
                continue;
            }
            bones_uploaded = true;
        }

        if (use_skinned && !skinned_bound) {
            bind_frame_uniforms(skinned_prog_, frame, model_matrix, normal_mat);
            skinned_bound = true;
        } else if (!use_skinned && !static_bound) {
            bind_frame_uniforms(static_prog_, frame, model_matrix, normal_mat);
            static_bound = true;
        }

        if (active_program != prog.handle) {
            gl::UseProgram(prog.handle);
            active_program = prog.handle;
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
        gl::ProgramUniform4fv(prog.handle, prog.u_albedo_tint, 1, glm::value_ptr(tint));
        gl::ProgramUniform1f(prog.handle, prog.u_metallic_factor, prim.metallic_factor * metallic_scale);
        gl::ProgramUniform1f(prog.handle, prog.u_roughness_factor, prim.roughness_factor * roughness_scale);

        gl::BindVertexArray(prim.vao);
        gl::DrawElements(GL_TRIANGLES, static_cast<GLsizei>(prim.index_count), GL_UNSIGNED_INT, nullptr);
        ++draws;
    }

    gl::BindVertexArray(0);
    gl::UseProgram(0);
    return draws;
}

}  // namespace irige::rhi
