#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>
#include <glm/glm.hpp>

#include "assets/skeleton.hpp"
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

/// Tightly packed 80-byte skinned vertex layout adding 4 bone indices (`uvec4`) and weights (`vec4`).
struct SkinnedPbrVertex {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec2 uv{0.0f};
    glm::vec4 tangent{1.0f, 0.0f, 0.0f, 1.0f};
    glm::uvec4 joints{0u, 0u, 0u, 0u};
    glm::vec4 weights{1.0f, 0.0f, 0.0f, 0.0f};
};

static_assert(sizeof(SkinnedPbrVertex) == 80, "SkinnedPbrVertex must stay tightly packed at 80 bytes");

/// CPU-decoded RGBA8 texture image ready for main-thread OpenGL upload.
struct CpuTextureData {
    int width{0};
    int height{0};
    std::vector<std::uint8_t> rgba_pixels{};
    bool srgb{false};
    GLenum wrap_s{GL_REPEAT};
    GLenum wrap_t{GL_REPEAT};
};

/// CPU-decoded submesh primitive + material bindings (zero OpenGL state).
struct CpuPrimitive {
    std::vector<PbrMeshVertex> static_vertices{};
    std::vector<SkinnedPbrVertex> skinned_vertices{};
    std::vector<std::uint32_t> indices{};

    glm::vec4 base_color_factor{1.0f};
    float metallic_factor{1.0f};
    float roughness_factor{1.0f};

    int albedo_tex{-1};
    int normal_tex{-1};
    int metallic_roughness_tex{-1};
    bool skinned{false};
};

/// Thread-safe CPU-side decoded glTF 2.0 / .glb asset ready for GPU upload.
struct CpuMeshModel {
    std::vector<CpuPrimitive> primitives{};
    std::vector<CpuTextureData> textures{};
    Skeleton skeleton{};
    bool has_skin{false};

    glm::vec3 aabb_min{0.0f};
    glm::vec3 aabb_max{0.0f};
    std::uint32_t total_triangles{0};

    [[nodiscard]] bool is_valid() const noexcept { return !primitives.empty(); }
    [[nodiscard]] bool is_skinned() const noexcept { return has_skin && !skeleton.empty(); }
    void clear() noexcept;
};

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
    bool skinned{false};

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
    Skeleton skeleton;
    bool has_skin{false};

    glm::vec3 aabb_min{0.0f};
    glm::vec3 aabb_max{0.0f};
    std::uint32_t total_triangles{0};
    std::size_t total_vram_bytes{0};

    [[nodiscard]] bool is_valid() const noexcept { return !primitives.empty(); }
    [[nodiscard]] bool is_skinned() const noexcept { return has_skin && !skeleton.empty(); }
    void destroy() noexcept;
};

/// Cross-platform glTF 2.0 / .glb asset loader powered by cgltf + stb_image.
class GltfImporter {
public:
    /// Phase 1 (Pure CPU Decode): Thread-safe parse of `.glb`/`.gltf` geometry, normals/tangents,
    /// skeletons, animation clips, and RGBA8 texture pixels with optional max-dimension downscale.
    static bool load_cpu_model(
        const std::filesystem::path& path,
        CpuMeshModel& out_model,
        std::string& out_error,
        int max_texture_dim = 0);

    /// Phase 2 (Main-Thread GPU Upload): Uploads a decoded `CpuMeshModel` into OpenGL 4.5 DSA
    /// buffers and compressed/mipmapped `Texture2D` objects.
    static bool upload_cpu_model(
        const CpuMeshModel& cpu_model,
        GpuMeshModel& out_model,
        std::string& out_error,
        const rhi::TextureBudgetConfig& budget = {},
        const rhi::TextureCompressionCaps* caps = nullptr);

    /// Synchronous convenience wrapper running Phase 1 CPU decode + Phase 2 GPU upload.
    static bool load(
        const std::filesystem::path& path,
        GpuMeshModel& out_model,
        std::string& out_error,
        const rhi::TextureBudgetConfig& budget = {},
        const rhi::TextureCompressionCaps* caps = nullptr);

    /// Parses only the skeleton hierarchy and animation clips without requiring an OpenGL context.
    static bool load_skeleton_only(
        const std::filesystem::path& path,
        Skeleton& out_skeleton,
        std::string& out_error);
};

}  // namespace irige::assets
