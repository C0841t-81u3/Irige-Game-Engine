#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>
#include <glm/glm.hpp>

#include "rhi/texture.hpp"

namespace irige::assets {

/// Tightly packed 48-byte vertex layout for imported glTF 2.0 / .glb PBR meshes.
struct PbrMeshVertex {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec2 uv{0.0f};
    glm::vec4 tangent{1.0f, 0.0f, 0.0f, 1.0f};
};

static_assert(sizeof(PbrMeshVertex) == 48, "PbrMeshVertex must stay tightly packed at 48 bytes");

/// Immutable GPU-resident submesh primitive + material bindings.
struct GpuPrimitive {
    std::uint32_t vao{0};
    std::uint32_t vbo{0};
    std::uint32_t ebo{0};
    std::uint32_t index_count{0};
    std::size_t vram_bytes{0};

    glm::vec4 base_color_factor{1.0f};
    float metallic_factor{1.0f};
    float roughness_factor{1.0f};

    int albedo_tex{-1};
    int normal_tex{-1};
    int metallic_roughness_tex{-1};

    GpuPrimitive() = default;
    ~GpuPrimitive();

    GpuPrimitive(const GpuPrimitive&) = delete;
    GpuPrimitive& operator=(const GpuPrimitive&) = delete;

    GpuPrimitive(GpuPrimitive&& other) noexcept;
    GpuPrimitive& operator=(GpuPrimitive&& other) noexcept;

    void destroy() noexcept;
};

/// Imported glTF 2.0 / .glb asset resident in GPU memory.
struct GpuMeshModel {
    std::vector<GpuPrimitive> primitives;
    std::vector<rhi::Texture2D> textures;

    glm::vec3 aabb_min{0.0f};
    glm::vec3 aabb_max{0.0f};
    std::uint32_t total_triangles{0};
    std::size_t total_vram_bytes{0};

    [[nodiscard]] bool is_valid() const noexcept { return !primitives.empty(); }
    void destroy() noexcept;
};

/// Cross-platform glTF 2.0 / .glb asset loader powered by cgltf + stb_image.
class GltfImporter {
public:
    /// Parses `.glb` or `.gltf` at `path`, generates fallback normals/tangents if absent,
    /// uploads immutable GPU meshes and mipmapped PBR textures into `out_model`.
    static bool load(
        const std::filesystem::path& path,
        GpuMeshModel& out_model,
        std::string& out_error);
};

}  // namespace irige::assets
