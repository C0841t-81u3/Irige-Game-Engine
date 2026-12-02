#include "world/terrain.hpp"

#include <algorithm>
#include <cmath>

#include "irige/c_api.h"

namespace irige::world {

HighlandConfig make_highland_config(rhi::QualityPreset preset, std::uint32_t seed) noexcept {
    HighlandConfig cfg{};
    cfg.seed = seed;
    switch (preset) {
        case rhi::QualityPreset::Low:
            cfg.grid_size = 128;
            break;
        case rhi::QualityPreset::Medium:
            cfg.grid_size = 256;
            break;
        case rhi::QualityPreset::High:
            cfg.grid_size = 512;
            break;
        case rhi::QualityPreset::Ultra:
            cfg.grid_size = 768;
            break;
    }
    return cfg;
}

float sample_highland_height(float x, float z, const HighlandConfig& cfg) noexcept {
    const IrigeTerrainParams params{
        cfg.world_size,
        cfg.max_height,
        cfg.seed,
        cfg.octaves,
    };
    return irige_terrain_sample_height(x, z, &params);
}

TerrainMesh generate_highland_terrain(const HighlandConfig& cfg) {
    HighlandConfig safe_cfg = cfg;
    safe_cfg.grid_size = std::max<std::uint32_t>(cfg.grid_size, 2u);
    safe_cfg.world_size = std::clamp(cfg.world_size, 16.0f, 4096.0f);
    safe_cfg.max_height = std::clamp(cfg.max_height, 1.0f, 500.0f);
    safe_cfg.octaves = std::clamp(cfg.octaves, 1u, 16u);

    const std::uint32_t n = safe_cfg.grid_size;

    TerrainMesh mesh;
    mesh.grid_size = n;
    mesh.world_size = safe_cfg.world_size;

    const float half = safe_cfg.world_size * 0.5f;
    const float step = safe_cfg.world_size / static_cast<float>(n - 1);

    mesh.vertices.resize(static_cast<std::size_t>(n) * n);
    mesh.indices.reserve(static_cast<std::size_t>(n - 1) * (n - 1) * 6);

    // 1. Sample deterministic elevations via Rust irige_core
    for (std::uint32_t gz = 0; gz < n; ++gz) {
        const float z = -half + static_cast<float>(gz) * step;
        for (std::uint32_t gx = 0; gx < n; ++gx) {
            const float x = -half + static_cast<float>(gx) * step;
            const float y = sample_highland_height(x, z, safe_cfg);
            mesh.vertices[static_cast<std::size_t>(gz) * n + gx].position = glm::vec3{x, y, z};
        }
    }

    // 2. Compute central-difference normals & slope/altitude biome weights
    const float safe_max_height = safe_cfg.max_height;
    for (std::uint32_t gz = 0; gz < n; ++gz) {
        const std::uint32_t zm = (gz > 0) ? (gz - 1) : 0;
        const std::uint32_t zp = (gz + 1 < n) ? (gz + 1) : (n - 1);
        for (std::uint32_t gx = 0; gx < n; ++gx) {
            const std::uint32_t xm = (gx > 0) ? (gx - 1) : 0;
            const std::uint32_t xp = (gx + 1 < n) ? (gx + 1) : (n - 1);

            const float hL = mesh.vertices[static_cast<std::size_t>(gz) * n + xm].position.y;
            const float hR = mesh.vertices[static_cast<std::size_t>(gz) * n + xp].position.y;
            const float hD = mesh.vertices[static_cast<std::size_t>(zm) * n + gx].position.y;
            const float hU = mesh.vertices[static_cast<std::size_t>(zp) * n + gx].position.y;

            const glm::vec3 normal = glm::normalize(glm::vec3{hL - hR, 2.0f * step, hD - hU});
            auto& v = mesh.vertices[static_cast<std::size_t>(gz) * n + gx];
            v.normal = normal;

            // Steepness drives exposed rock cliffs; altitude blends ochre earth & alpine grass
            const float slope = 1.0f - std::clamp(normal.y, 0.0f, 1.0f);
            const float alt_norm = std::clamp(v.position.y / safe_max_height, 0.0f, 1.0f);

            const float rock_w = std::clamp((slope - 0.14f) * 4.2f, 0.0f, 1.0f);
            const float grass_w = (1.0f - rock_w) * std::clamp(1.0f - std::abs(alt_norm - 0.55f) * 2.2f, 0.15f, 1.0f);
            const float soil_w = std::max(0.0f, 1.0f - rock_w - grass_w);

            const float inv_sum = 1.0f / std::max(0.0001f, grass_w + soil_w + rock_w);
            v.biome = glm::vec3{grass_w * inv_sum, soil_w * inv_sum, rock_w * inv_sum};
        }
    }

    // 3. Build triangle index buffer (CCW winding)
    for (std::uint32_t gz = 0; gz < n - 1; ++gz) {
        for (std::uint32_t gx = 0; gx < n - 1; ++gx) {
            const std::uint32_t i0 = gz * n + gx;
            const std::uint32_t i1 = i0 + 1;
            const std::uint32_t i2 = i0 + n;
            const std::uint32_t i3 = i2 + 1;

            mesh.indices.push_back(i0);
            mesh.indices.push_back(i2);
            mesh.indices.push_back(i1);

            mesh.indices.push_back(i1);
            mesh.indices.push_back(i2);
            mesh.indices.push_back(i3);
        }
    }

    return mesh;
}

}  // namespace irige::world
