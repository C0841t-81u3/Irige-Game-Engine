#include "assets/gltf_importer_internal.hpp"

#include <cstddef>
#include <utility>

#include "rhi/gl_loader.hpp"

namespace irige::assets {

namespace {

bool create_base_mesh_buffers(
    const void* vdata,
    std::size_t vbytes,
    std::size_t vstride,
    std::size_t pos_off,
    std::size_t norm_off,
    std::size_t uv_off,
    std::size_t tan_off,
    const std::vector<std::uint32_t>& indices,
    GpuPrimitive& out_prim) noexcept {
    if (!vdata || vbytes == 0 || indices.empty() ||
        !rhi::gl::CreateVertexArrays || !rhi::gl::CreateBuffers || !rhi::gl::NamedBufferStorage ||
        !rhi::gl::VertexArrayVertexBuffer || !rhi::gl::VertexArrayElementBuffer ||
        !rhi::gl::EnableVertexArrayAttrib || !rhi::gl::VertexArrayAttribFormat ||
        !rhi::gl::VertexArrayAttribBinding) {
        return false;
    }

    rhi::gl::CreateVertexArrays(1, &out_prim.vao);
    rhi::gl::CreateBuffers(1, &out_prim.vbo);
    rhi::gl::CreateBuffers(1, &out_prim.ebo);

    const auto ibytes = static_cast<GLsizeiptr>(indices.size() * sizeof(std::uint32_t));
    rhi::gl::NamedBufferStorage(out_prim.vbo, static_cast<GLsizeiptr>(vbytes), vdata, 0);
    rhi::gl::NamedBufferStorage(out_prim.ebo, ibytes, indices.data(), 0);

    rhi::gl::VertexArrayVertexBuffer(out_prim.vao, 0, out_prim.vbo, 0, static_cast<GLsizei>(vstride));
    rhi::gl::VertexArrayElementBuffer(out_prim.vao, out_prim.ebo);

    rhi::gl::EnableVertexArrayAttrib(out_prim.vao, 0);
    rhi::gl::VertexArrayAttribFormat(out_prim.vao, 0, 3, GL_FLOAT, GL_FALSE, static_cast<GLuint>(pos_off));
    rhi::gl::VertexArrayAttribBinding(out_prim.vao, 0, 0);

    rhi::gl::EnableVertexArrayAttrib(out_prim.vao, 1);
    rhi::gl::VertexArrayAttribFormat(out_prim.vao, 1, 3, GL_FLOAT, GL_FALSE, static_cast<GLuint>(norm_off));
    rhi::gl::VertexArrayAttribBinding(out_prim.vao, 1, 0);

    rhi::gl::EnableVertexArrayAttrib(out_prim.vao, 2);
    rhi::gl::VertexArrayAttribFormat(out_prim.vao, 2, 2, GL_FLOAT, GL_FALSE, static_cast<GLuint>(uv_off));
    rhi::gl::VertexArrayAttribBinding(out_prim.vao, 2, 0);

    rhi::gl::EnableVertexArrayAttrib(out_prim.vao, 3);
    rhi::gl::VertexArrayAttribFormat(out_prim.vao, 3, 4, GL_FLOAT, GL_FALSE, static_cast<GLuint>(tan_off));
    rhi::gl::VertexArrayAttribBinding(out_prim.vao, 3, 0);

    out_prim.index_count = static_cast<std::uint32_t>(indices.size());
    out_prim.vram_bytes = vbytes + static_cast<std::size_t>(ibytes);
    return true;
}

}  // namespace

namespace detail {

bool upload_static_primitive_gpu(
    const std::vector<PbrMeshVertex>& vertices,
    const std::vector<std::uint32_t>& indices,
    GpuPrimitive& out_prim) noexcept {
    if (!create_base_mesh_buffers(
            vertices.data(),
            vertices.size() * sizeof(PbrMeshVertex),
            sizeof(PbrMeshVertex),
            offsetof(PbrMeshVertex, position),
            offsetof(PbrMeshVertex, normal),
            offsetof(PbrMeshVertex, uv),
            offsetof(PbrMeshVertex, tangent),
            indices,
            out_prim)) {
        return false;
    }
    out_prim.skinned = false;
    return true;
}

bool upload_skinned_primitive_gpu(
    const std::vector<SkinnedPbrVertex>& vertices,
    const std::vector<std::uint32_t>& indices,
    GpuPrimitive& out_prim) noexcept {
    if (!rhi::gl::VertexArrayAttribIFormat) {
        return false;
    }
    if (!create_base_mesh_buffers(
            vertices.data(),
            vertices.size() * sizeof(SkinnedPbrVertex),
            sizeof(SkinnedPbrVertex),
            offsetof(SkinnedPbrVertex, position),
            offsetof(SkinnedPbrVertex, normal),
            offsetof(SkinnedPbrVertex, uv),
            offsetof(SkinnedPbrVertex, tangent),
            indices,
            out_prim)) {
        return false;
    }

    rhi::gl::EnableVertexArrayAttrib(out_prim.vao, 4);
    rhi::gl::VertexArrayAttribIFormat(
        out_prim.vao, 4, 4, GL_UNSIGNED_INT, static_cast<GLuint>(offsetof(SkinnedPbrVertex, joints)));
    rhi::gl::VertexArrayAttribBinding(out_prim.vao, 4, 0);

    rhi::gl::EnableVertexArrayAttrib(out_prim.vao, 5);
    rhi::gl::VertexArrayAttribFormat(
        out_prim.vao, 5, 4, GL_FLOAT, GL_FALSE, static_cast<GLuint>(offsetof(SkinnedPbrVertex, weights)));
    rhi::gl::VertexArrayAttribBinding(out_prim.vao, 5, 0);

    out_prim.skinned = true;
    return true;
}

}  // namespace detail

GpuPrimitive::~GpuPrimitive() {
    destroy();
}

GpuPrimitive::GpuPrimitive(GpuPrimitive&& other) noexcept
    : vao(other.vao),
      vbo(other.vbo),
      ebo(other.ebo),
      index_count(other.index_count),
      vram_bytes(other.vram_bytes),
      base_color_factor(other.base_color_factor),
      metallic_factor(other.metallic_factor),
      roughness_factor(other.roughness_factor),
      albedo_tex(other.albedo_tex),
      normal_tex(other.normal_tex),
      metallic_roughness_tex(other.metallic_roughness_tex),
      skinned(other.skinned) {
    other.vao = 0;
    other.vbo = 0;
    other.ebo = 0;
    other.index_count = 0;
    other.vram_bytes = 0;
    other.skinned = false;
}

GpuPrimitive& GpuPrimitive::operator=(GpuPrimitive&& other) noexcept {
    if (this != &other) {
        destroy();
        vao = other.vao;
        vbo = other.vbo;
        ebo = other.ebo;
        index_count = other.index_count;
        vram_bytes = other.vram_bytes;
        base_color_factor = other.base_color_factor;
        metallic_factor = other.metallic_factor;
        roughness_factor = other.roughness_factor;
        albedo_tex = other.albedo_tex;
        normal_tex = other.normal_tex;
        metallic_roughness_tex = other.metallic_roughness_tex;
        skinned = other.skinned;

        other.vao = 0;
        other.vbo = 0;
        other.ebo = 0;
        other.index_count = 0;
        other.vram_bytes = 0;
        other.skinned = false;
    }
    return *this;
}

void GpuPrimitive::destroy() noexcept {
    if (ebo && rhi::gl::DeleteBuffers) {
        rhi::gl::DeleteBuffers(1, &ebo);
        ebo = 0;
    }
    if (vbo && rhi::gl::DeleteBuffers) {
        rhi::gl::DeleteBuffers(1, &vbo);
        vbo = 0;
    }
    if (vao && rhi::gl::DeleteVertexArrays) {
        rhi::gl::DeleteVertexArrays(1, &vao);
        vao = 0;
    }
    index_count = 0;
    vram_bytes = 0;
    skinned = false;
}

void GpuMeshModel::destroy() noexcept {
    primitives.clear();
    textures.clear();
    skeleton.clear();
    has_skin = false;
    aabb_min = glm::vec3{0.0f};
    aabb_max = glm::vec3{0.0f};
    total_triangles = 0;
    total_vram_bytes = 0;
}

bool GltfImporter::upload_cpu_model(
    const CpuMeshModel& cpu_model,
    GpuMeshModel& out_model,
    std::string& out_error,
    const rhi::TextureBudgetConfig& budget,
    const rhi::TextureCompressionCaps* caps) {
    out_model.destroy();
    out_error.clear();

    if (!cpu_model.is_valid()) {
        out_error = "CPU mesh model contains zero primitives";
        return false;
    }

    rhi::TextureCompressionCaps probed_caps{};
    const rhi::TextureCompressionCaps* effective_caps = caps;
    if (!effective_caps && budget.enable_compression) {
        probed_caps = rhi::probe_texture_compression_caps();
        effective_caps = &probed_caps;
    }

    out_model.textures.reserve(cpu_model.textures.size());
    for (const CpuTextureData& ct : cpu_model.textures) {
        rhi::Texture2D tex;
        if (ct.width > 0 && ct.height > 0 && !ct.rgba_pixels.empty()) {
            (void)tex.create_rgba8(
                ct.width,
                ct.height,
                ct.rgba_pixels.data(),
                ct.srgb,
                true,
                ct.wrap_s,
                ct.wrap_t,
                GL_LINEAR_MIPMAP_LINEAR,
                GL_LINEAR,
                &budget,
                effective_caps);
        }
        out_model.textures.push_back(std::move(tex));
    }

    out_model.primitives.reserve(cpu_model.primitives.size());
    for (const CpuPrimitive& cp : cpu_model.primitives) {
        GpuPrimitive gpu_prim;
        const bool uploaded = cp.skinned
            ? detail::upload_skinned_primitive_gpu(cp.skinned_vertices, cp.indices, gpu_prim)
            : detail::upload_static_primitive_gpu(cp.static_vertices, cp.indices, gpu_prim);
        if (!uploaded) {
            continue;
        }
        gpu_prim.base_color_factor = cp.base_color_factor;
        gpu_prim.metallic_factor = cp.metallic_factor;
        gpu_prim.roughness_factor = cp.roughness_factor;
        gpu_prim.albedo_tex = cp.albedo_tex;
        gpu_prim.normal_tex = cp.normal_tex;
        gpu_prim.metallic_roughness_tex = cp.metallic_roughness_tex;

        out_model.total_triangles += gpu_prim.index_count / 3u;
        out_model.total_vram_bytes += gpu_prim.vram_bytes;
        if (gpu_prim.skinned) {
            out_model.has_skin = true;
        }
        out_model.primitives.push_back(std::move(gpu_prim));
    }

    if (out_model.primitives.empty()) {
        out_model.destroy();
        out_error = "OpenGL 4.5 DSA upload failed for all primitives";
        return false;
    }

    out_model.skeleton = cpu_model.skeleton;
    out_model.has_skin = out_model.has_skin && !out_model.skeleton.empty();
    out_model.aabb_min = cpu_model.aabb_min;
    out_model.aabb_max = cpu_model.aabb_max;
    for (const auto& tex : out_model.textures) {
        out_model.total_vram_bytes += tex.vram_bytes();
    }
    return true;
}

bool GltfImporter::load(
    const std::filesystem::path& path,
    GpuMeshModel& out_model,
    std::string& out_error,
    const rhi::TextureBudgetConfig& budget,
    const rhi::TextureCompressionCaps* caps) {
    out_model.destroy();
    CpuMeshModel cpu_model;
    const int max_dim = rhi::max_texture_dimension_for_quality(budget.quality);
    if (!load_cpu_model(path, cpu_model, out_error, max_dim)) {
        return false;
    }
    return upload_cpu_model(cpu_model, out_model, out_error, budget, caps);
}

}  // namespace irige::assets
