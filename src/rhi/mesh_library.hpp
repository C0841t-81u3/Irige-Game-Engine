#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>

#include "irige/c_api.h"

namespace irige::rhi {

/// Compact 24-byte vertex layout for instanced procedural meshes (position + outward normal).
struct MeshLibVertex {
    glm::vec3 position;
    glm::vec3 normal;
};

static_assert(sizeof(MeshLibVertex) == 24, "MeshLibVertex must stay tightly packed at 24 bytes");

/// Offset descriptor for one submesh inside the static megabuffer.
struct SubMeshDesc {
    std::uint32_t index_count{0};
    std::uint32_t first_index{0};
    std::int32_t base_vertex{0};
};

/// Single-VBO / single-EBO OpenGL 4.5 DSA static mesh megabuffer containing 3 procedural
/// mesh families across 3 distance-based LOD tiers (`kTotalSubmeshes = 9`):
///   Family 0 = Pawn / Capsule   (slots 0..2: LOD0 / LOD1 / LOD2)
///   Family 1 = Obelisk / Pillar (slots 3..5: LOD0 / LOD1 / LOD2)
///   Family 2 = Crate / Monolith (slots 6..8: LOD0 / LOD1 / LOD2)
class MeshLibrary {
public:
    static constexpr std::size_t kMeshFamilies = IRIGE_ECS_MESH_COUNT;
    static constexpr std::size_t kLodLevels = IRIGE_ECS_LOD_COUNT;
    static constexpr std::size_t kTotalSubmeshes = kMeshFamilies * kLodLevels;
    static constexpr std::size_t kMeshCount = kMeshFamilies;

    MeshLibrary() = default;
    ~MeshLibrary();

    MeshLibrary(const MeshLibrary&) = delete;
    MeshLibrary& operator=(const MeshLibrary&) = delete;

    /// Builds and uploads all procedural meshes + LODs once into immutable GPU storage.
    bool create();

    /// Releases VAO, VBO, and EBO handles.
    void destroy() noexcept;

    [[nodiscard]] bool is_valid() const noexcept { return vao_ != 0 && vbo_ != 0 && ebo_ != 0; }
    [[nodiscard]] std::uint32_t vao() const noexcept { return vao_; }
    [[nodiscard]] const SubMeshDesc& submesh(std::size_t family, std::size_t lod = 0) const noexcept {
        return submeshes_[family * kLodLevels + lod];
    }
    [[nodiscard]] const SubMeshDesc& submesh_slot(std::size_t slot) const noexcept {
        return submeshes_[slot];
    }
    [[nodiscard]] std::size_t vram_bytes() const noexcept { return vram_bytes_; }
    [[nodiscard]] std::uint32_t total_triangles() const noexcept { return total_indices_ / 3u; }

private:
    std::uint32_t vao_{0};
    std::uint32_t vbo_{0};
    std::uint32_t ebo_{0};
    std::size_t vram_bytes_{0};
    std::uint32_t total_indices_{0};
    std::array<SubMeshDesc, kTotalSubmeshes> submeshes_{};
};

}  // namespace irige::rhi
