#include "rhi/renderer.hpp"
#include "rhi/gl_loader.hpp"
#include "rhi/shader_utils.hpp"

#include <cmath>
#include <cstddef>
#include <iostream>
#include <glm/gtc/type_ptr.hpp>

namespace irige::rhi {

namespace {

std::string gl_string_safe(GLenum name) {
    if (!gl::GetString) {
        return "Unknown";
    }
    const unsigned char* raw = gl::GetString(name);
    return raw ? reinterpret_cast<const char*>(raw) : "Unknown";
}

}  // namespace

GLRenderer::~GLRenderer() {
    release_mesh();
    if (program_) {
        gl::DeleteProgram(program_);
        program_ = 0;
    }
}

void GLRenderer::release_mesh() noexcept {
    if (ebo_) {
        gl::DeleteBuffers(1, &ebo_);
        ebo_ = 0;
    }
    if (vbo_) {
        gl::DeleteBuffers(1, &vbo_);
        vbo_ = 0;
    }
    if (vao_) {
        gl::DeleteVertexArrays(1, &vao_);
        vao_ = 0;
    }
    index_count_ = 0;
    vram_bytes_ = 0;
}

bool GLRenderer::init(const RendererInitDesc& desc) {
    if (desc.backend != BackendAPI::OpenGL45) {
        std::cerr << "[RHI/GL] Unsupported backend passed to GLRenderer\n";
        return false;
    }
    if (!gl::load_gl45(desc.proc_loader)) {
        std::cerr << "[RHI/GL] Failed to load OpenGL 4.5 Core DSA functions\n";
        return false;
    }

    device_info_.backend = BackendAPI::OpenGL45;
    device_info_.vendor = gl_string_safe(GL_VENDOR);
    device_info_.renderer = gl_string_safe(GL_RENDERER);
    device_info_.api_version = gl_string_safe(GL_VERSION);

    if (program_) {
        gl::DeleteProgram(program_);
        program_ = 0;
    }

    program_ = build_gl_program_from_files(desc.vert_shader_path, desc.frag_shader_path);
    if (!program_) {
        return false;
    }

    u_view_proj_       = gl::GetUniformLocation(program_, "uViewProj");
    u_model_           = gl::GetUniformLocation(program_, "uModel");
    u_normal_matrix_   = gl::GetUniformLocation(program_, "uNormalMatrix");
    u_light_view_proj_ = gl::GetUniformLocation(program_, "uLightViewProj");
    u_shadow_map_      = gl::GetUniformLocation(program_, "uShadowMap");
    u_camera_pos_      = gl::GetUniformLocation(program_, "uCameraPos");
    u_sun_dir_         = gl::GetUniformLocation(program_, "uSunDir");
    u_sun_color_       = gl::GetUniformLocation(program_, "uSunColor");
    u_fog_density_     = gl::GetUniformLocation(program_, "uFogDensity");
    u_shadow_enabled_  = gl::GetUniformLocation(program_, "uShadowEnabled");
    u_shadow_bias_     = gl::GetUniformLocation(program_, "uShadowBias");

    gl::Enable(GL_DEPTH_TEST);
    gl::Enable(GL_CULL_FACE);
    gl::CullFace(GL_BACK);
    gl::FrontFace(GL_CCW);
    gl::Enable(GL_FRAMEBUFFER_SRGB);
    return true;
}

void GLRenderer::upload_terrain(const MeshDataView& mesh) {
    release_mesh();
    if (mesh.vertices.empty() || mesh.indices.empty()) {
        return;
    }

    // Immutable GPU storage via OpenGL 4.5 DSA (zero driver re-allocation overhead)
    gl::CreateVertexArrays(1, &vao_);
    gl::CreateBuffers(1, &vbo_);
    gl::CreateBuffers(1, &ebo_);

    const auto vbytes = static_cast<GLsizeiptr>(mesh.vertices.size() * sizeof(MeshVertex));
    const auto ibytes = static_cast<GLsizeiptr>(mesh.indices.size() * sizeof(std::uint32_t));
    gl::NamedBufferStorage(vbo_, vbytes, mesh.vertices.data(), 0);
    gl::NamedBufferStorage(ebo_, ibytes, mesh.indices.data(), 0);

    gl::VertexArrayVertexBuffer(vao_, 0, vbo_, 0, static_cast<GLsizei>(sizeof(MeshVertex)));
    gl::VertexArrayElementBuffer(vao_, ebo_);

    // Location 0: position (vec3)
    gl::EnableVertexArrayAttrib(vao_, 0);
    gl::VertexArrayAttribFormat(vao_, 0, 3, GL_FLOAT, GL_FALSE, static_cast<GLuint>(offsetof(MeshVertex, position)));
    gl::VertexArrayAttribBinding(vao_, 0, 0);

    // Location 1: normal (vec3)
    gl::EnableVertexArrayAttrib(vao_, 1);
    gl::VertexArrayAttribFormat(vao_, 1, 3, GL_FLOAT, GL_FALSE, static_cast<GLuint>(offsetof(MeshVertex, normal)));
    gl::VertexArrayAttribBinding(vao_, 1, 0);

    // Location 2: biome material weights (vec3)
    gl::EnableVertexArrayAttrib(vao_, 2);
    gl::VertexArrayAttribFormat(vao_, 2, 3, GL_FLOAT, GL_FALSE, static_cast<GLuint>(offsetof(MeshVertex, biome)));
    gl::VertexArrayAttribBinding(vao_, 2, 0);

    index_count_ = static_cast<std::uint32_t>(mesh.indices.size());
    vram_bytes_ = static_cast<std::size_t>(vbytes) + static_cast<std::size_t>(ibytes);
}

void GLRenderer::set_wireframe(bool enabled) noexcept {
    wireframe_ = enabled;
    gl::PolygonMode(GL_FRONT_AND_BACK, enabled ? GL_LINE : GL_FILL);
}

void GLRenderer::resize(int width, int height) noexcept {
    gl::Viewport(0, 0, width, height);
}

void GLRenderer::begin_frame() noexcept {
    // Restore 3D pipeline state cleanly after any preceding UI pass
    gl::Enable(GL_DEPTH_TEST);
    gl::Enable(GL_CULL_FACE);
    gl::CullFace(GL_BACK);
    gl::FrontFace(GL_CCW);
    gl::Disable(GL_BLEND);
    gl::Disable(GL_SCISSOR_TEST);
    gl::Enable(GL_FRAMEBUFFER_SRGB);
    gl::PolygonMode(GL_FRONT_AND_BACK, wireframe_ ? GL_LINE : GL_FILL);

    // Cool alpine dusk-blue sky clear color (linear space)
    gl::ClearColor(0.24f, 0.38f, 0.56f, 1.0f);
    gl::Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void GLRenderer::draw_terrain(const FrameUniforms& frame) noexcept {
    if (!program_ || !vao_ || index_count_ == 0) {
        return;
    }
    gl::ProgramUniformMatrix4fv(program_, u_view_proj_, 1, GL_FALSE, glm::value_ptr(frame.view_proj));
    if (u_model_ >= 0) {
        gl::ProgramUniformMatrix4fv(program_, u_model_, 1, GL_FALSE, glm::value_ptr(frame.model));
    }
    if (u_normal_matrix_ >= 0) {
        const glm::mat3 upper(frame.model);
        const float det = glm::determinant(upper);
        const glm::mat3 normal_mat = (std::abs(det) > 1e-6f)
            ? glm::transpose(glm::inverse(upper))
            : glm::mat3(1.0f);
        gl::ProgramUniformMatrix3fv(program_, u_normal_matrix_, 1, GL_FALSE, glm::value_ptr(normal_mat));
    }
    if (u_light_view_proj_ >= 0) {
        gl::ProgramUniformMatrix4fv(program_, u_light_view_proj_, 1, GL_FALSE, glm::value_ptr(frame.light_view_proj));
    }
    if (u_shadow_map_ >= 0 && gl::ProgramUniform1i) {
        gl::ProgramUniform1i(program_, u_shadow_map_, 3);
    }
    if (frame.shadow_map_texture != 0 && gl::BindTextureUnit) {
        gl::BindTextureUnit(3, frame.shadow_map_texture);
    }
    if (u_shadow_enabled_ >= 0) {
        const float enabled = (frame.shadow_map_texture != 0 && frame.shadow_enabled > 0.5f) ? 1.0f : 0.0f;
        gl::ProgramUniform1f(program_, u_shadow_enabled_, enabled);
    }
    if (u_shadow_bias_ >= 0) {
        gl::ProgramUniform1f(program_, u_shadow_bias_, frame.shadow_bias);
    }
    gl::ProgramUniform3fv(program_, u_camera_pos_, 1, glm::value_ptr(frame.camera_pos));
    gl::ProgramUniform3fv(program_, u_sun_dir_, 1, glm::value_ptr(frame.sun_dir));
    gl::ProgramUniform3fv(program_, u_sun_color_, 1, glm::value_ptr(frame.sun_color));
    gl::ProgramUniform1f(program_, u_fog_density_, frame.fog_density);

    gl::UseProgram(program_);
    draw_terrain_geometry();
    gl::UseProgram(0);
}

void GLRenderer::draw_terrain_geometry() noexcept {
    if (!vao_ || index_count_ == 0) {
        return;
    }
    gl::BindVertexArray(vao_);
    gl::DrawElements(GL_TRIANGLES, static_cast<GLsizei>(index_count_), GL_UNSIGNED_INT, nullptr);
    gl::BindVertexArray(0);
}

void GLRenderer::begin_backbuffer_pass(int width, int height) noexcept {
    gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
    gl::Disable(GL_FRAMEBUFFER_SRGB);
    gl::Disable(GL_SCISSOR_TEST);
    gl::PolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    gl::Viewport(0, 0, width > 0 ? width : 1, height > 0 ? height : 1);
    gl::ClearColor(0.098f, 0.114f, 0.141f, 1.0f);
    gl::Clear(GL_COLOR_BUFFER_BIT);
}

std::unique_ptr<IRenderer> create_renderer(BackendAPI backend) {
    switch (backend) {
        case BackendAPI::OpenGL45:
            return std::make_unique<GLRenderer>();
        case BackendAPI::Vulkan:
            std::cerr << "[RHI] Vulkan backend is scheduled for Stage 4; falling back is disabled.\n";
            return nullptr;
    }
    return nullptr;
}

const char* quality_preset_name(QualityPreset preset) noexcept {
    switch (preset) {
        case QualityPreset::Low:    return "Low";
        case QualityPreset::Medium: return "Medium";
        case QualityPreset::High:   return "High";
        case QualityPreset::Ultra:  return "Ultra";
    }
    return "Medium";
}

}  // namespace irige::rhi
