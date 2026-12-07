#include "rhi/sky_pass.hpp"

#include <algorithm>
#include <cmath>
#include <glm/gtc/type_ptr.hpp>

#include "rhi/gl_loader.hpp"
#include "rhi/shader_utils.hpp"

namespace irige::rhi {

namespace {

[[nodiscard]] float smoothstep_cpu(float edge0, float edge1, float x) noexcept {
    const float t = std::clamp((x - edge0) / std::max(edge1 - edge0, 1e-6f), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

}  // namespace

SkyPass::~SkyPass() {
    shutdown();
}

bool SkyPass::init(const std::string& vert_shader_path, const std::string& frag_shader_path) {
    if (!gl::CreateVertexArrays || !gl::BindVertexArray || !gl::DrawArrays ||
        !gl::DepthFunc || !gl::DepthMask || !gl::GetUniformLocation ||
        !gl::ProgramUniformMatrix4fv || !gl::ProgramUniform3fv || !gl::ProgramUniform1f) {
        return false;
    }

    shutdown();

    program_ = build_gl_program_from_files(vert_shader_path, frag_shader_path);
    if (!program_) {
        return false;
    }

    gl::CreateVertexArrays(1, &empty_vao_);
    if (!empty_vao_) {
        shutdown();
        return false;
    }

    u_inv_view_proj_      = gl::GetUniformLocation(program_, "uInvViewProj");
    u_camera_pos_         = gl::GetUniformLocation(program_, "uCameraPos");
    u_sun_dir_            = gl::GetUniformLocation(program_, "uSunDir");
    u_sun_color_          = gl::GetUniformLocation(program_, "uSunColor");
    u_sky_turbidity_      = gl::GetUniformLocation(program_, "uSkyTurbidity");
    u_atmosphere_density_ = gl::GetUniformLocation(program_, "uAtmosphereDensity");
    u_fog_density_        = gl::GetUniformLocation(program_, "uFogDensity");
    return true;
}

void SkyPass::shutdown() noexcept {
    if (empty_vao_ && gl::DeleteVertexArrays) {
        gl::DeleteVertexArrays(1, &empty_vao_);
        empty_vao_ = 0;
    }
    if (program_ && gl::DeleteProgram) {
        gl::DeleteProgram(program_);
        program_ = 0;
    }
}

void SkyPass::draw(const FrameUniforms& frame) const noexcept {
    if (!is_valid()) {
        return;
    }

    gl::Enable(GL_DEPTH_TEST);
    gl::DepthFunc(GL_LEQUAL);
    gl::DepthMask(GL_FALSE);
    gl::Disable(GL_BLEND);
    gl::PolygonMode(GL_FRONT_AND_BACK, GL_FILL);

    if (u_inv_view_proj_ >= 0) {
        gl::ProgramUniformMatrix4fv(
            program_, u_inv_view_proj_, 1, GL_FALSE, glm::value_ptr(frame.inv_view_proj));
    }
    if (u_camera_pos_ >= 0) {
        gl::ProgramUniform3fv(program_, u_camera_pos_, 1, glm::value_ptr(frame.camera_pos));
    }
    if (u_sun_dir_ >= 0) {
        gl::ProgramUniform3fv(program_, u_sun_dir_, 1, glm::value_ptr(frame.sun_dir));
    }
    if (u_sun_color_ >= 0) {
        gl::ProgramUniform3fv(program_, u_sun_color_, 1, glm::value_ptr(frame.sun_color));
    }
    if (u_sky_turbidity_ >= 0) {
        gl::ProgramUniform1f(program_, u_sky_turbidity_, frame.sky_turbidity);
    }
    if (u_atmosphere_density_ >= 0) {
        gl::ProgramUniform1f(program_, u_atmosphere_density_, frame.atmosphere_density);
    }
    if (u_fog_density_ >= 0) {
        gl::ProgramUniform1f(program_, u_fog_density_, frame.fog_density);
    }

    gl::UseProgram(program_);
    gl::BindVertexArray(empty_vao_);
    gl::DrawArrays(GL_TRIANGLES, 0, 3);
    gl::BindVertexArray(0);
    gl::UseProgram(0);

    gl::DepthMask(GL_TRUE);
    gl::DepthFunc(GL_LESS);
}

glm::vec3 SkyPass::compute_horizon_fog_color(
    const glm::vec3& view_dir,
    const glm::vec3& sun_dir,
    const glm::vec3& sun_color,
    float turbidity,
    float atmosphere_density) noexcept {
    const float v_len = glm::length(view_dir);
    const glm::vec3 raw_v = (v_len > 1e-5f) ? (view_dir / v_len) : glm::vec3{0.0f, 0.0f, -1.0f};
    const glm::vec3 v = glm::normalize(glm::vec3{raw_v.x, std::max(raw_v.y, 0.0f), raw_v.z});
    const float l_len = glm::length(sun_dir);
    const glm::vec3 l = (l_len > 1e-5f) ? (sun_dir / l_len) : glm::vec3{0.0f, 1.0f, 0.0f};

    const float safe_turb = std::clamp(turbidity, 1.0f, 12.0f);
    const float safe_dens = std::clamp(atmosphere_density, 0.05f, 4.0f);
    const float sun_luma = glm::dot(sun_color, glm::vec3{0.2126f, 0.7152f, 0.0722f});
    const float sun_power = std::clamp(
        std::max({sun_color.r, sun_color.g, sun_color.b}) / 3.2f, 0.0f, 2.5f);

    const float day_factor = smoothstep_cpu(-0.08f, 0.16f, l.y) * std::clamp(sun_power, 0.0f, 1.8f);
    const float twilight_factor = smoothstep_cpu(-0.18f, 0.04f, l.y) *
                                  (1.0f - smoothstep_cpu(0.04f, 0.28f, l.y)) *
                                  std::clamp(sun_power, 0.0f, 1.8f);

    const float m_sun = 1.0f / (std::max(l.y, 0.0f) + 0.055f);
    const float m_view = 1.0f / (std::max(v.y, 0.0f) + 0.085f);

    const glm::vec3 beta_r = glm::vec3{0.16f, 0.40f, 0.96f} * safe_dens;
    const glm::vec3 beta_m = glm::vec3{0.032f * safe_turb * safe_dens};
    const glm::vec3 sun_trans = glm::exp(-(beta_r * 0.45f + beta_m * 0.65f) * m_sun);

    const float cos_theta = std::clamp(glm::dot(v, l), -1.0f, 1.0f);
    const float phase_r = 0.75f * (1.0f + cos_theta * cos_theta);
    constexpr float kG = 0.76f;
    constexpr float kG2 = kG * kG;
    const float denom_m = std::max(std::pow(std::max(1.0f + kG2 - 2.0f * kG * cos_theta, 0.002f), 1.5f), 0.002f);
    const float phase_m = (1.0f - kG2) / denom_m;

    const glm::vec3 view_scatter = glm::vec3{1.0f} - glm::exp(-(beta_r + beta_m) * m_view);
    const glm::vec3 neutral_solar = glm::mix(glm::vec3{sun_luma}, sun_color, 0.25f);
    const glm::vec3 rayleigh_scatter = (beta_r * phase_r / glm::max(beta_r + beta_m, glm::vec3{0.001f})) *
                                       view_scatter * sun_trans * neutral_solar * 0.45f;
    const glm::vec3 mie_scatter = (beta_m * phase_m * 0.35f / glm::max(beta_r + beta_m, glm::vec3{0.001f})) *
                                  view_scatter * sun_trans * sun_color * 0.45f;

    const glm::vec3 zenith_base = glm::vec3{0.11f, 0.28f, 0.72f} * day_factor +
                                  glm::vec3{0.03f, 0.05f, 0.16f} * twilight_factor;
    const float warm_horizon = std::clamp(
        twilight_factor * 1.3f + (1.0f - smoothstep_cpu(0.05f, 0.45f, l.y)) * 0.45f, 0.0f, 1.0f);
    const glm::vec3 horizon_haze = glm::mix(
        glm::vec3{0.26f, 0.42f, 0.64f}, glm::vec3{0.92f, 0.40f, 0.13f}, warm_horizon) *
        (0.35f + 0.12f * safe_turb) * std::clamp(sun_power, 0.0f, 1.5f);
    const float horizon_mix = std::exp(-std::max(v.y, 0.0f) * (4.2f / std::max(safe_dens, 0.25f)));
    const glm::vec3 multi_scatter = glm::mix(zenith_base, horizon_haze, horizon_mix);

    return rayleigh_scatter + mie_scatter + multi_scatter + glm::vec3{0.012f, 0.018f, 0.032f};
}

}  // namespace irige::rhi
