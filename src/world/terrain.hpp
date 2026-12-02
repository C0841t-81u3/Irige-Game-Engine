#pragma once

#include <cstdint>
#include <vector>
#include <glm/glm.hpp>

#include "rhi/renderer.hpp"

namespace irige::world {

using TerrainVertex = rhi::MeshVertex;

struct TerrainMesh {
    std::vector<TerrainVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::uint32_t grid_size{0};
    float world_size{0.0f};

    [[nodiscard]] rhi::MeshDataView as_view() const noexcept {
        return rhi::MeshDataView{vertices, indices};
    }
};

struct HighlandConfig {
    std::uint32_t grid_size{256};   // 256x256 -> ~130k triangles (~7.3 MB VRAM)
    float world_size{360.0f};       // 360m x 360m alpine valley and terraced ridges
    float max_height{48.0f};        // Peak alpine elevation relief
    std::uint32_t seed{1337u};      // Default deterministic terrain seed
    std::uint32_t octaves{4u};      // FBM octave count
};

/// Returns a terrain configuration tuned for the requested hardware quality tier.
[[nodiscard]] HighlandConfig make_highland_config(rhi::QualityPreset preset, std::uint32_t seed = 1337u) noexcept;

/// Evaluates deterministic alpine highland elevation via the Rust irige_core C11 ABI.
float sample_highland_height(float x, float z, const HighlandConfig& cfg) noexcept;

/// Generates a contiguous indexed triangle mesh with central-difference normals and biome weights.
TerrainMesh generate_highland_terrain(const HighlandConfig& cfg);

}  // namespace irige::world
