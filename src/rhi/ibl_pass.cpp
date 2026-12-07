#include "rhi/ibl_pass.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "rhi/gl_loader.hpp"

namespace irige::rhi {

namespace {

constexpr float kPi = 3.14159265359f;

[[nodiscard]] float radical_inverse_vdc(std::uint32_t bits) noexcept {
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return static_cast<float>(bits) * 2.3283064365386963e-10f;
}

[[nodiscard]] glm::vec3 importance_sample_ggx(float u1, float u2, float roughness) noexcept {
    const float a = roughness * roughness;
    const float phi = 2.0f * kPi * u1;
    const float cos_theta = std::sqrt((1.0f - u2) / std::max(1.0f + (a * a - 1.0f) * u2, 1e-6f));
    const float sin_theta = std::sqrt(std::max(1.0f - cos_theta * cos_theta, 0.0f));
    return glm::vec3{
        std::cos(phi) * sin_theta,
        std::sin(phi) * sin_theta,
        cos_theta,
    };
}

[[nodiscard]] float geometry_schlick_ggx_ibl(float n_dot_x, float roughness) noexcept {
    const float k = (roughness * roughness) * 0.5f;
    return n_dot_x / std::max(n_dot_x * (1.0f - k) + k, 1e-5f);
}

[[nodiscard]] float geometry_smith_ibl(float n_dot_v, float n_dot_l, float roughness) noexcept {
    return geometry_schlick_ggx_ibl(n_dot_v, roughness) *
           geometry_schlick_ggx_ibl(n_dot_l, roughness);
}

}  // namespace

IblPass::~IblPass() {
    shutdown();
}

glm::vec2 IblPass::integrate_brdf(float n_dot_v, float roughness) noexcept {
    const float safe_ndotv = std::clamp(n_dot_v, 1e-3f, 1.0f);
    const float safe_rough = std::clamp(roughness, 0.02f, 1.0f);

    const glm::vec3 v{
        std::sqrt(std::max(1.0f - safe_ndotv * safe_ndotv, 0.0f)),
        0.0f,
        safe_ndotv,
    };

    float accum_a = 0.0f;
    float accum_b = 0.0f;
    const float inv_samples = 1.0f / static_cast<float>(kBrdfSampleCount);

    for (std::uint32_t i = 0u; i < kBrdfSampleCount; ++i) {
        const float u1 = static_cast<float>(i) * inv_samples;
        const float u2 = radical_inverse_vdc(i);
        const glm::vec3 h = importance_sample_ggx(u1, u2, safe_rough);
        const float v_dot_h = std::max(glm::dot(v, h), 0.0f);
        const glm::vec3 l = glm::normalize(2.0f * glm::dot(v, h) * h - v);

        const float n_dot_l = std::max(l.z, 0.0f);
        const float n_dot_h = std::max(h.z, 0.0f);
        if (n_dot_l > 0.0f) {
            const float g = geometry_smith_ibl(safe_ndotv, n_dot_l, safe_rough);
            const float g_vis = (g * v_dot_h) / std::max(n_dot_h * safe_ndotv, 1e-5f);
            const float one_minus = 1.0f - v_dot_h;
            const float om2 = one_minus * one_minus;
            const float fc = om2 * om2 * one_minus;
            accum_a += (1.0f - fc) * g_vis;
            accum_b += fc * g_vis;
        }
    }

    return glm::clamp(glm::vec2{accum_a * inv_samples, accum_b * inv_samples}, glm::vec2{0.0f}, glm::vec2{1.0f});
}

bool IblPass::init() {
    if (!gl::CreateTextures || !gl::TextureStorage2D || !gl::TextureSubImage2D ||
        !gl::TextureParameteri) {
        return false;
    }

    shutdown();

    // Generate compact 128x128 RG BRDF LUT once at RHI startup (zero per-frame allocations)
    constexpr std::size_t kTexels =
        static_cast<std::size_t>(kBrdfLutSize) * static_cast<std::size_t>(kBrdfLutSize);
    std::vector<float> lut_rg(kTexels * 2u, 0.0f);

    const float inv_size = 1.0f / static_cast<float>(kBrdfLutSize);
    for (int y = 0; y < kBrdfLutSize; ++y) {
        const float roughness = (static_cast<float>(y) + 0.5f) * inv_size;
        for (int x = 0; x < kBrdfLutSize; ++x) {
            const float n_dot_v = (static_cast<float>(x) + 0.5f) * inv_size;
            const glm::vec2 rg = integrate_brdf(n_dot_v, roughness);
            const std::size_t idx =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(kBrdfLutSize) +
                 static_cast<std::size_t>(x)) * 2u;
            lut_rg[idx + 0u] = rg.x;
            lut_rg[idx + 1u] = rg.y;
        }
    }

    gl::CreateTextures(GL_TEXTURE_2D, 1, &brdf_lut_tex_);
    if (!brdf_lut_tex_) {
        return false;
    }
    gl::TextureStorage2D(brdf_lut_tex_, 1, GL_RG16F, kBrdfLutSize, kBrdfLutSize);
    gl::TextureSubImage2D(
        brdf_lut_tex_,
        0,
        0,
        0,
        kBrdfLutSize,
        kBrdfLutSize,
        GL_RG,
        GL_FLOAT,
        lut_rg.data());
    gl::TextureParameteri(brdf_lut_tex_, GL_TEXTURE_MIN_FILTER, static_cast<GLint>(GL_LINEAR));
    gl::TextureParameteri(brdf_lut_tex_, GL_TEXTURE_MAG_FILTER, static_cast<GLint>(GL_LINEAR));
    gl::TextureParameteri(brdf_lut_tex_, GL_TEXTURE_WRAP_S, static_cast<GLint>(GL_CLAMP_TO_EDGE));
    gl::TextureParameteri(brdf_lut_tex_, GL_TEXTURE_WRAP_T, static_cast<GLint>(GL_CLAMP_TO_EDGE));
    return true;
}

void IblPass::shutdown() noexcept {
    if (brdf_lut_tex_ && gl::DeleteTextures) {
        gl::DeleteTextures(1, &brdf_lut_tex_);
        brdf_lut_tex_ = 0;
    }
}

}  // namespace irige::rhi
