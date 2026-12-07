#include "rhi/pbr_uniforms.hpp"

#include <glm/gtc/type_ptr.hpp>

#include "rhi/gl_loader.hpp"
#include "rhi/renderer.hpp"

namespace irige::rhi {

PbrFrameUniformLocations query_pbr_frame_uniforms(std::uint32_t program) noexcept {
    PbrFrameUniformLocations locs{};
    if (!program || !gl::GetUniformLocation) {
        return locs;
    }
    locs.u_view_proj = gl::GetUniformLocation(program, "uViewProj");
    locs.u_view_matrix = gl::GetUniformLocation(program, "uViewMatrix");
    locs.u_light_view_projs = gl::GetUniformLocation(program, "uLightViewProjs[0]");
    if (locs.u_light_view_projs < 0) {
        locs.u_light_view_projs = gl::GetUniformLocation(program, "uLightViewProjs");
    }
    locs.u_cascade_splits = gl::GetUniformLocation(program, "uCascadeSplits");
    locs.u_shadow_map_array = gl::GetUniformLocation(program, "uShadowMapArray");
    locs.u_brdf_lut = gl::GetUniformLocation(program, "uBrdfLut");
    locs.u_has_brdf_lut = gl::GetUniformLocation(program, "uHasBrdfLut");
    locs.u_camera_pos = gl::GetUniformLocation(program, "uCameraPos");
    locs.u_sun_dir = gl::GetUniformLocation(program, "uSunDir");
    locs.u_sun_color = gl::GetUniformLocation(program, "uSunColor");
    locs.u_fog_density = gl::GetUniformLocation(program, "uFogDensity");
    locs.u_sky_turbidity = gl::GetUniformLocation(program, "uSkyTurbidity");
    locs.u_atmosphere_density = gl::GetUniformLocation(program, "uAtmosphereDensity");
    locs.u_ibl_intensity = gl::GetUniformLocation(program, "uIblIntensity");
    locs.u_shadow_enabled = gl::GetUniformLocation(program, "uShadowEnabled");
    locs.u_shadow_bias = gl::GetUniformLocation(program, "uShadowBias");
    locs.u_shadow_pcf_radius = gl::GetUniformLocation(program, "uShadowPcfRadius");
    locs.u_debug_cascades = gl::GetUniformLocation(program, "uDebugCascades");
    return locs;
}

void bind_pbr_frame_uniforms(
    std::uint32_t program,
    const PbrFrameUniformLocations& locs,
    const FrameUniforms& frame) noexcept {
    if (!program) {
        return;
    }
    if (locs.u_view_proj >= 0) {
        gl::ProgramUniformMatrix4fv(
            program, locs.u_view_proj, 1, GL_FALSE, glm::value_ptr(frame.view_proj));
    }
    if (locs.u_view_matrix >= 0) {
        gl::ProgramUniformMatrix4fv(
            program, locs.u_view_matrix, 1, GL_FALSE, glm::value_ptr(frame.view_matrix));
    }
    if (locs.u_light_view_projs >= 0) {
        gl::ProgramUniformMatrix4fv(
            program,
            locs.u_light_view_projs,
            static_cast<GLsizei>(frame.light_view_projs.size()),
            GL_FALSE,
            glm::value_ptr(frame.light_view_projs[0]));
    }
    if (locs.u_cascade_splits >= 0) {
        gl::ProgramUniform3fv(
            program, locs.u_cascade_splits, 1, glm::value_ptr(frame.cascade_splits));
    }
    if (locs.u_shadow_map_array >= 0 && gl::ProgramUniform1i) {
        gl::ProgramUniform1i(program, locs.u_shadow_map_array, 3);
    }
    if (gl::BindTextureUnit) {
        gl::BindTextureUnit(3u, frame.shadow_map_texture);
    }
    if (locs.u_brdf_lut >= 0 && gl::ProgramUniform1i) {
        gl::ProgramUniform1i(program, locs.u_brdf_lut, 4);
    }
    if (gl::BindTextureUnit) {
        gl::BindTextureUnit(4u, frame.brdf_lut_texture);
    }
    if (locs.u_has_brdf_lut >= 0) {
        gl::ProgramUniform1f(
            program, locs.u_has_brdf_lut, frame.brdf_lut_texture != 0u ? 1.0f : 0.0f);
    }
    if (locs.u_camera_pos >= 0) {
        gl::ProgramUniform3fv(program, locs.u_camera_pos, 1, glm::value_ptr(frame.camera_pos));
    }
    if (locs.u_sun_dir >= 0) {
        gl::ProgramUniform3fv(program, locs.u_sun_dir, 1, glm::value_ptr(frame.sun_dir));
    }
    if (locs.u_sun_color >= 0) {
        gl::ProgramUniform3fv(program, locs.u_sun_color, 1, glm::value_ptr(frame.sun_color));
    }
    if (locs.u_fog_density >= 0) {
        gl::ProgramUniform1f(program, locs.u_fog_density, frame.fog_density);
    }
    if (locs.u_sky_turbidity >= 0) {
        gl::ProgramUniform1f(program, locs.u_sky_turbidity, frame.sky_turbidity);
    }
    if (locs.u_atmosphere_density >= 0) {
        gl::ProgramUniform1f(program, locs.u_atmosphere_density, frame.atmosphere_density);
    }
    if (locs.u_ibl_intensity >= 0) {
        gl::ProgramUniform1f(program, locs.u_ibl_intensity, frame.ibl_intensity);
    }
    if (locs.u_shadow_enabled >= 0) {
        const float enabled = (frame.shadow_map_texture != 0u && frame.shadow_enabled > 0.5f)
            ? 1.0f : 0.0f;
        gl::ProgramUniform1f(program, locs.u_shadow_enabled, enabled);
    }
    if (locs.u_shadow_bias >= 0) {
        gl::ProgramUniform1f(program, locs.u_shadow_bias, frame.shadow_bias);
    }
    if (locs.u_shadow_pcf_radius >= 0 && gl::ProgramUniform1i) {
        gl::ProgramUniform1i(program, locs.u_shadow_pcf_radius, frame.shadow_pcf_radius);
    }
    if (locs.u_debug_cascades >= 0) {
        gl::ProgramUniform1f(program, locs.u_debug_cascades, frame.debug_cascades);
    }
}

void extract_frustum_planes(const glm::mat4& vp, float out_planes[24]) noexcept {
    const glm::vec4 row0{vp[0][0], vp[1][0], vp[2][0], vp[3][0]};
    const glm::vec4 row1{vp[0][1], vp[1][1], vp[2][1], vp[3][1]};
    const glm::vec4 row2{vp[0][2], vp[1][2], vp[2][2], vp[3][2]};
    const glm::vec4 row3{vp[0][3], vp[1][3], vp[2][3], vp[3][3]};

    const glm::vec4 raw[6] = {
        row3 + row0,
        row3 - row0,
        row3 + row1,
        row3 - row1,
        row3 + row2,
        row3 - row2,
    };

    for (int i = 0; i < 6; ++i) {
        const float len = glm::length(glm::vec3(raw[i]));
        const glm::vec4 norm = (len > 1e-6f) ? (raw[i] / len) : glm::vec4{0.0f, 1.0f, 0.0f, 0.0f};
        out_planes[i * 4 + 0] = norm.x;
        out_planes[i * 4 + 1] = norm.y;
        out_planes[i * 4 + 2] = norm.z;
        out_planes[i * 4 + 3] = norm.w;
    }
}

}  // namespace irige::rhi
