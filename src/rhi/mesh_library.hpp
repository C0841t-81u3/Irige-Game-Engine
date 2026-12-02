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

/// Single-VBO / single-EBO OpenGL 4.5 DSA static mesh megabuffer containing 3 procedural meshes:
///   0 = Pawn / Capsule
///   1 = Obelisk / Pillar
///   2 = Crate / Monolith
class MeshLibrary {
public:
    static constexpr std::size_t kMeshCount = IRIGE_ECS_MESH_COUNT;

    MeshLibrary() = default;
    ~MeshLibrary();

    MeshLibrary(const MeshLibrary&) = delete;
    MeshLibrary& operator=(const MeshLibrary&) = delete;

    /// Builds and uploads all procedural meshes once into immutable GPU storage.
    bool create();

    /// Releases VAO, VBO, and EBO handles.
    void destroy() noexcept;

    [[nodiscard]] bool is_valid() const noexcept { return vao_ != 0 && vbo_ != 0 && ebo_ != 0; }
    [[nodiscard]] std::uint32_t vao() const noexcept { return vao_; }
    [[nodiscard]] const SubMeshDesc& submesh(std::size_t idx) const noexcept { return submeshes_[idx]; }
    [[nodiscard]] std::size_t vram_bytes() const noexcept { return vram_bytes_; }
    [[nodiscard]] std::uint32_t total_triangles() const noexcept { return total_indices_ / 3u; }

private:
    std::uint32_t vao_{0};
    std::uint32_t vbo_{0};
    std::uint32_t ebo_{0};
    std::size_t vram_bytes_{0};
    std::uint32_t total_indices_{0};
    std::array<SubMeshDesc, kMeshCount> submeshes_{};
};

}  // namespace irige::rhi
