#pragma once

#include <array>
#include <filesystem>
#include <vector>

#include <cgltf.h>

#include "assets/gltf_importer.hpp"

namespace irige::assets::detail {

struct CgltfGuard {
    cgltf_data* data{nullptr};
    ~CgltfGuard() {
        if (data) {
            cgltf_free(data);
        }
    }
};

struct CachedTexKey {
    const cgltf_image* image{nullptr};
    bool srgb{false};
    GLenum wrap_s{0x2901u};
    GLenum wrap_t{0x2901u};
    int tex_index{-1};
};

struct ExtractedSkinMap {
    std::array<int, kMaxBones> raw_to_topo{};
    std::vector<const cgltf_node*> topo_nodes{};
};

void extract_skeleton_and_animations(
    const cgltf_data& data,
    Skeleton& out_skeleton,
    ExtractedSkinMap& out_map);

void downscale_rgba8_box(
    const std::uint8_t* src,
    int src_w,
    int src_h,
    int max_dim,
    std::vector<std::uint8_t>& out_pixels,
    int& out_w,
    int& out_h);

int decode_or_reuse_cpu_texture(
    const cgltf_texture_view& tex_view,
    bool srgb,
    const std::filesystem::path& base_dir,
    int max_texture_dim,
    std::vector<CachedTexKey>& cache,
    std::vector<CpuTextureData>& out_textures);

bool upload_static_primitive_gpu(
    const std::vector<PbrMeshVertex>& vertices,
    const std::vector<std::uint32_t>& indices,
    GpuPrimitive& out_prim) noexcept;

bool upload_skinned_primitive_gpu(
    const std::vector<SkinnedPbrVertex>& vertices,
    const std::vector<std::uint32_t>& indices,
    GpuPrimitive& out_prim) noexcept;

}  // namespace irige::assets::detail
