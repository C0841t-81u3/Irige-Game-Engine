#include "assets/gltf_importer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <glm/gtc/type_ptr.hpp>

#include <cgltf.h>
#include <stb_image.h>

#include "rhi/gl_loader.hpp"

namespace irige::assets {

namespace {

struct CgltfGuard {
    cgltf_data* data{nullptr};
    ~CgltfGuard() {
        if (data) {
            cgltf_free(data);
        }
    }
};

GLenum gl_wrap_from_gltf(cgltf_int wrap) noexcept {
    switch (wrap) {
        case 33071: return ::GL_CLAMP_TO_EDGE;
        case 33648: return ::GL_MIRRORED_REPEAT;
        case 10497:
        default:    return ::GL_REPEAT;
    }
}

template <typename VertexT>
void compute_fallback_normals(
    std::vector<VertexT>& verts,
    const std::vector<std::uint32_t>& indices) noexcept {
    for (auto& v : verts) {
        v.normal = glm::vec3{0.0f};
    }
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        const std::uint32_t i0 = indices[i];
        const std::uint32_t i1 = indices[i + 1];
        const std::uint32_t i2 = indices[i + 2];
        if (i0 >= verts.size() || i1 >= verts.size() || i2 >= verts.size()) {
            continue;
        }
        const glm::vec3 e1 = verts[i1].position - verts[i0].position;
        const glm::vec3 e2 = verts[i2].position - verts[i0].position;
        const glm::vec3 fn = glm::cross(e1, e2);
        verts[i0].normal += fn;
        verts[i1].normal += fn;
        verts[i2].normal += fn;
    }
    for (auto& v : verts) {
        const float len = glm::length(v.normal);
        v.normal = (len > 1e-6f) ? (v.normal / len) : glm::vec3{0.0f, 1.0f, 0.0f};
    }
}

template <typename VertexT>
void compute_fallback_tangents(
    std::vector<VertexT>& verts,
    const std::vector<std::uint32_t>& indices) {
    std::vector<glm::vec3> tan1(verts.size(), glm::vec3{0.0f});
    std::vector<glm::vec3> tan2(verts.size(), glm::vec3{0.0f});

    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        const std::uint32_t i0 = indices[i];
        const std::uint32_t i1 = indices[i + 1];
        const std::uint32_t i2 = indices[i + 2];
        if (i0 >= verts.size() || i1 >= verts.size() || i2 >= verts.size()) {
            continue;
        }

        const glm::vec3& p0 = verts[i0].position;
        const glm::vec3& p1 = verts[i1].position;
        const glm::vec3& p2 = verts[i2].position;
        const glm::vec2& w0 = verts[i0].uv;
        const glm::vec2& w1 = verts[i1].uv;
        const glm::vec2& w2 = verts[i2].uv;

        const glm::vec3 e1 = p1 - p0;
        const glm::vec3 e2 = p2 - p0;
        const glm::vec2 d1 = w1 - w0;
        const glm::vec2 d2 = w2 - w0;

        const float det = d1.x * d2.y - d2.x * d1.y;
        if (std::abs(det) < 1e-8f) {
            continue;
        }
        const float r = 1.0f / det;
        const glm::vec3 sdir = (e1 * d2.y - e2 * d1.y) * r;
        const glm::vec3 tdir = (e2 * d1.x - e1 * d2.x) * r;

        tan1[i0] += sdir;
        tan1[i1] += sdir;
        tan1[i2] += sdir;
        tan2[i0] += tdir;
        tan2[i1] += tdir;
        tan2[i2] += tdir;
    }

    for (std::size_t i = 0; i < verts.size(); ++i) {
        const glm::vec3& n = verts[i].normal;
        const glm::vec3& t = tan1[i];
        glm::vec3 ortho = t - n * glm::dot(n, t);
        const float len = glm::length(ortho);
        if (len > 1e-5f) {
            ortho /= len;
            const float handedness = (glm::dot(glm::cross(n, ortho), tan2[i]) < 0.0f) ? -1.0f : 1.0f;
            verts[i].tangent = glm::vec4{ortho, handedness};
        } else {
            const glm::vec3 up = (std::abs(n.y) < 0.99f) ? glm::vec3{0.0f, 1.0f, 0.0f} : glm::vec3{1.0f, 0.0f, 0.0f};
            verts[i].tangent = glm::vec4{glm::normalize(glm::cross(up, n)), 1.0f};
        }
    }
}

struct CachedTexKey {
    const cgltf_image* image{nullptr};
    bool srgb{false};
    GLenum wrap_s{::GL_REPEAT};
    GLenum wrap_t{::GL_REPEAT};
    int tex_index{-1};
};

int load_or_reuse_texture(
    const cgltf_texture_view& tex_view,
    bool srgb,
    const std::filesystem::path& base_dir,
    std::vector<CachedTexKey>& cache,
    std::vector<rhi::Texture2D>& out_textures) {
    if (!tex_view.texture || !tex_view.texture->image) {
        return -1;
    }
    const cgltf_image* img = tex_view.texture->image;
    const GLenum wrap_s = tex_view.texture->sampler
        ? gl_wrap_from_gltf(tex_view.texture->sampler->wrap_s)
        : ::GL_REPEAT;
    const GLenum wrap_t = tex_view.texture->sampler
        ? gl_wrap_from_gltf(tex_view.texture->sampler->wrap_t)
        : ::GL_REPEAT;

    for (const auto& entry : cache) {
        if (entry.image == img && entry.srgb == srgb && entry.wrap_s == wrap_s && entry.wrap_t == wrap_t) {
            return entry.tex_index;
        }
    }

    int w = 0;
    int h = 0;
    int comp = 0;
    stbi_uc* pixels = nullptr;
    stbi_set_flip_vertically_on_load(0);

    if (img->buffer_view && img->buffer_view->buffer && img->buffer_view->buffer->data) {
        const std::uint8_t* ptr = cgltf_buffer_view_data(img->buffer_view);
        if (ptr && img->buffer_view->size > 0 &&
            img->buffer_view->size <= static_cast<cgltf_size>(std::numeric_limits<int>::max())) {
            pixels = stbi_load_from_memory(ptr, static_cast<int>(img->buffer_view->size), &w, &h, &comp, 4);
        }
    } else if (img->uri && img->uri[0] != '\0') {
        if (std::strncmp(img->uri, "data:", 5) == 0) {
            const char* comma = std::strchr(img->uri, ',');
            if (comma && std::strstr(img->uri, ";base64") != nullptr && comma > img->uri) {
                const char* b64 = comma + 1;
                const std::size_t b64_len = std::strlen(b64);
                const std::size_t approx_bytes = (b64_len / 4u) * 3u + 4u;
                void* decoded = nullptr;
                cgltf_options opts{};
                if (cgltf_load_buffer_base64(&opts, approx_bytes, b64, &decoded) == cgltf_result_success && decoded) {
                    pixels = stbi_load_from_memory(
                        static_cast<const stbi_uc*>(decoded),
                        static_cast<int>(approx_bytes),
                        &w, &h, &comp, 4);
                    std::free(decoded);
                }
            }
        } else {
            std::string uri_copy(img->uri);
            cgltf_decode_uri(uri_copy.data());
            const std::filesystem::path img_path = base_dir / std::filesystem::path(uri_copy.c_str());
            pixels = stbi_load(img_path.string().c_str(), &w, &h, &comp, 4);
        }
    }

    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) {
            stbi_image_free(pixels);
        }
        return -1;
    }

    rhi::Texture2D tex;
    const bool ok = tex.create_rgba8(w, h, pixels, srgb, true, wrap_s, wrap_t);
    stbi_image_free(pixels);
    if (!ok) {
        return -1;
    }

    const int new_idx = static_cast<int>(out_textures.size());
    out_textures.push_back(std::move(tex));
    cache.push_back(CachedTexKey{img, srgb, wrap_s, wrap_t, new_idx});
    return new_idx;
}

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

void extract_node_bind_trs(
    const cgltf_node& node,
    glm::vec3& out_t,
    glm::quat& out_r,
    glm::vec3& out_s) noexcept {
    if (node.has_matrix) {
        const glm::mat4 m = glm::make_mat4(node.matrix);
        out_t = glm::vec3(m[3]);
        glm::vec3 c0{m[0]};
        glm::vec3 c1{m[1]};
        glm::vec3 c2{m[2]};
        const float sx = std::max(glm::length(c0), 1e-5f);
        const float sy = std::max(glm::length(c1), 1e-5f);
        const float sz = std::max(glm::length(c2), 1e-5f);
        out_s = glm::vec3{sx, sy, sz};
        glm::mat3 rot_m{c0 / sx, c1 / sy, c2 / sz};
        out_r = glm::normalize(glm::quat_cast(rot_m));
        return;
    }

    out_t = node.has_translation
        ? glm::vec3{node.translation[0], node.translation[1], node.translation[2]}
        : glm::vec3{0.0f};
    out_r = node.has_rotation
        ? glm::normalize(glm::quat{node.rotation[3], node.rotation[0], node.rotation[1], node.rotation[2]})
        : glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
    out_s = node.has_scale
        ? glm::vec3{node.scale[0], node.scale[1], node.scale[2]}
        : glm::vec3{1.0f};
}

struct ExtractedSkinMap {
    std::array<int, kMaxBones> raw_to_topo{};
    std::vector<const cgltf_node*> topo_nodes{};
};

void extract_skeleton_and_animations(
    const cgltf_data& data,
    Skeleton& out_skeleton,
    ExtractedSkinMap& out_map) {
    out_skeleton.clear();
    out_map.raw_to_topo.fill(0);
    out_map.topo_nodes.clear();

    if (data.skins_count == 0) {
        return;
    }

    const cgltf_skin* primary_skin = &data.skins[0];
    for (cgltf_size ni = 0; ni < data.nodes_count; ++ni) {
        if (data.nodes[ni].mesh && data.nodes[ni].skin) {
            primary_skin = data.nodes[ni].skin;
            break;
        }
    }

    if (!primary_skin || primary_skin->joints_count == 0) {
        return;
    }

    const std::size_t raw_count = std::min<std::size_t>(
        static_cast<std::size_t>(primary_skin->joints_count), kMaxBones);

    auto find_raw_index = [&](const cgltf_node* target) -> int {
        for (std::size_t ri = 0; ri < raw_count; ++ri) {
            if (primary_skin->joints[ri] == target) {
                return static_cast<int>(ri);
            }
        }
        return -1;
    };

    std::array<int, kMaxBones> raw_parent{};
    raw_parent.fill(-1);
    for (std::size_t ri = 0; ri < raw_count; ++ri) {
        const cgltf_node* curr = primary_skin->joints[ri] ? primary_skin->joints[ri]->parent : nullptr;
        while (curr) {
            const int p = find_raw_index(curr);
            if (p >= 0 && static_cast<std::size_t>(p) != ri) {
                raw_parent[ri] = p;
                break;
            }
            curr = curr->parent;
        }
    }

    // Topological DFS ensuring every parent joint precedes all descendants
    std::array<bool, kMaxBones> visited{};
    std::vector<std::size_t> topo_to_raw;
    topo_to_raw.reserve(raw_count);

    auto visit = [&](auto&& self, std::size_t ri) -> void {
        if (visited[ri]) {
            return;
        }
        visited[ri] = true;
        if (raw_parent[ri] >= 0) {
            self(self, static_cast<std::size_t>(raw_parent[ri]));
        }
        out_map.raw_to_topo[ri] = static_cast<int>(topo_to_raw.size());
        topo_to_raw.push_back(ri);
    };

    for (std::size_t ri = 0; ri < raw_count; ++ri) {
        visit(visit, ri);
    }

    out_skeleton.joints.resize(topo_to_raw.size());
    out_map.topo_nodes.resize(topo_to_raw.size(), nullptr);

    for (std::size_t ti = 0; ti < topo_to_raw.size(); ++ti) {
        const std::size_t ri = topo_to_raw[ti];
        const cgltf_node* jnode = primary_skin->joints[ri];
        out_map.topo_nodes[ti] = jnode;

        BoneJoint& joint = out_skeleton.joints[ti];
        if (jnode && jnode->name) {
            Skeleton::copy_label(joint.name, jnode->name);
        } else {
            char fallback[32];
            std::snprintf(fallback, sizeof(fallback), "Joint_%zu", ti);
            Skeleton::copy_label(joint.name, fallback);
        }

        joint.parent_index = (raw_parent[ri] >= 0)
            ? out_map.raw_to_topo[static_cast<std::size_t>(raw_parent[ri])]
            : -1;

        if (jnode) {
            extract_node_bind_trs(*jnode, joint.bind_translation, joint.bind_rotation, joint.bind_scale);
        }

        if (primary_skin->inverse_bind_matrices && ri < primary_skin->inverse_bind_matrices->count) {
            float raw_ibm[16]{};
            cgltf_accessor_read_float(primary_skin->inverse_bind_matrices, ri, raw_ibm, 16);
            joint.inverse_bind_matrix = glm::make_mat4(raw_ibm);
        } else {
            joint.inverse_bind_matrix = glm::mat4{1.0f};
        }
    }

    auto find_topo_node = [&](const cgltf_node* node_ptr) -> int {
        for (std::size_t ti = 0; ti < out_map.topo_nodes.size(); ++ti) {
            if (out_map.topo_nodes[ti] == node_ptr) {
                return static_cast<int>(ti);
            }
        }
        return -1;
    };

    out_skeleton.clips.reserve(static_cast<std::size_t>(data.animations_count));
    for (cgltf_size ai = 0; ai < data.animations_count; ++ai) {
        const cgltf_animation& anim = data.animations[ai];
        AnimationClip clip{};
        if (anim.name && anim.name[0] != '\0') {
            Skeleton::copy_label(clip.name, anim.name);
        } else {
            char fallback[32];
            std::snprintf(fallback, sizeof(fallback), "Clip_%zu", static_cast<std::size_t>(ai));
            Skeleton::copy_label(clip.name, fallback);
        }
        clip.channels.resize(out_skeleton.joints.size());

        for (cgltf_size ci = 0; ci < anim.channels_count; ++ci) {
            const cgltf_animation_channel& ch = anim.channels[ci];
            if (!ch.target_node || !ch.sampler || !ch.sampler->input || !ch.sampler->output) {
                continue;
            }
            const int joint_idx = find_topo_node(ch.target_node);
            if (joint_idx < 0 || static_cast<std::size_t>(joint_idx) >= clip.channels.size()) {
                continue;
            }

            const cgltf_animation_sampler& samp = *ch.sampler;
            const std::size_t key_count = static_cast<std::size_t>(samp.input->count);
            if (key_count == 0) {
                continue;
            }

            const InterpolationMode mode = (samp.interpolation == cgltf_interpolation_type_step)
                ? InterpolationMode::Step
                : InterpolationMode::Linear;
            const std::size_t value_stride =
                (samp.interpolation == cgltf_interpolation_type_cubic_spline) ? 3u : 1u;
            const std::size_t value_offset = (value_stride == 3u) ? 1u : 0u;

            JointChannel& jch = clip.channels[static_cast<std::size_t>(joint_idx)];
            if (ch.target_path == cgltf_animation_path_type_translation) {
                jch.translation_interp = mode;
                jch.translation_keys.resize(key_count);
                for (std::size_t k = 0; k < key_count; ++k) {
                    float t = 0.0f;
                    float v[3]{};
                    cgltf_accessor_read_float(samp.input, k, &t, 1);
                    const cgltf_size out_idx = static_cast<cgltf_size>(k * value_stride + value_offset);
                    if (out_idx < samp.output->count) {
                        cgltf_accessor_read_float(samp.output, out_idx, v, 3);
                    }
                    jch.translation_keys[k] = Vec3Key{t, glm::vec3{v[0], v[1], v[2]}};
                    clip.duration = std::max(clip.duration, t);
                }
                std::stable_sort(jch.translation_keys.begin(), jch.translation_keys.end(),
                                 [](const Vec3Key& a, const Vec3Key& b) { return a.time < b.time; });
            } else if (ch.target_path == cgltf_animation_path_type_rotation) {
                jch.rotation_interp = mode;
                jch.rotation_keys.resize(key_count);
                for (std::size_t k = 0; k < key_count; ++k) {
                    float t = 0.0f;
                    float q[4]{0.0f, 0.0f, 0.0f, 1.0f};
                    cgltf_accessor_read_float(samp.input, k, &t, 1);
                    const cgltf_size out_idx = static_cast<cgltf_size>(k * value_stride + value_offset);
                    if (out_idx < samp.output->count) {
                        cgltf_accessor_read_float(samp.output, out_idx, q, 4);
                    }
                    jch.rotation_keys[k] = QuatKey{t, glm::normalize(glm::quat{q[3], q[0], q[1], q[2]})};
                    clip.duration = std::max(clip.duration, t);
                }
                std::stable_sort(jch.rotation_keys.begin(), jch.rotation_keys.end(),
                                 [](const QuatKey& a, const QuatKey& b) { return a.time < b.time; });
            } else if (ch.target_path == cgltf_animation_path_type_scale) {
                jch.scale_interp = mode;
                jch.scale_keys.resize(key_count);
                for (std::size_t k = 0; k < key_count; ++k) {
                    float t = 0.0f;
                    float v[3]{1.0f, 1.0f, 1.0f};
                    cgltf_accessor_read_float(samp.input, k, &t, 1);
                    const cgltf_size out_idx = static_cast<cgltf_size>(k * value_stride + value_offset);
                    if (out_idx < samp.output->count) {
                        cgltf_accessor_read_float(samp.output, out_idx, v, 3);
                    }
                    jch.scale_keys[k] = Vec3Key{t, glm::vec3{v[0], v[1], v[2]}};
                    clip.duration = std::max(clip.duration, t);
                }
                std::stable_sort(jch.scale_keys.begin(), jch.scale_keys.end(),
                                 [](const Vec3Key& a, const Vec3Key& b) { return a.time < b.time; });
            }
        }

        out_skeleton.clips.push_back(std::move(clip));
    }
}

}  // namespace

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

bool GltfImporter::load_skeleton_only(
    const std::filesystem::path& path,
    Skeleton& out_skeleton,
    std::string& out_error) {
    out_skeleton.clear();
    out_error.clear();

    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || !std::filesystem::is_regular_file(path, ec)) {
        out_error = "Model file does not exist";
        return false;
    }

    const std::string path_str = path.string();
    cgltf_options options{};
    CgltfGuard guard{};
    if (cgltf_parse_file(&options, path_str.c_str(), &guard.data) != cgltf_result_success || !guard.data) {
        out_error = "Failed to parse glTF/GLB container";
        return false;
    }
    if (cgltf_load_buffers(&options, guard.data, path_str.c_str()) != cgltf_result_success) {
        out_error = "Failed to load glTF binary buffers";
        return false;
    }

    ExtractedSkinMap skin_map{};
    extract_skeleton_and_animations(*guard.data, out_skeleton, skin_map);
    return true;
}

bool GltfImporter::load(
    const std::filesystem::path& path,
    GpuMeshModel& out_model,
    std::string& out_error) {
    out_model.destroy();
    out_error.clear();

    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || !std::filesystem::is_regular_file(path, ec)) {
        out_error = "Model file does not exist";
        return false;
    }

    const std::string path_str = path.string();
    cgltf_options options{};
    CgltfGuard guard{};
    const cgltf_result parse_res = cgltf_parse_file(&options, path_str.c_str(), &guard.data);
    if (parse_res != cgltf_result_success || !guard.data) {
        out_error = "Failed to parse glTF/GLB container";
        return false;
    }

    const cgltf_result buf_res = cgltf_load_buffers(&options, guard.data, path_str.c_str());
    if (buf_res != cgltf_result_success) {
        out_error = "Failed to load glTF binary buffers";
        return false;
    }

    if (guard.data->meshes_count == 0) {
        out_error = "glTF asset contains zero meshes";
        return false;
    }

    ExtractedSkinMap skin_map{};
    extract_skeleton_and_animations(*guard.data, out_model.skeleton, skin_map);
    const std::size_t bone_count = out_model.skeleton.bone_count();

    const std::filesystem::path base_dir = path.parent_path();
    std::vector<CachedTexKey> tex_cache;
    glm::vec3 min_bound{std::numeric_limits<float>::max()};
    glm::vec3 max_bound{std::numeric_limits<float>::lowest()};

    auto import_mesh = [&](const cgltf_mesh& mesh, const glm::mat4& node_xform, bool node_has_skin) {
        const glm::mat4 effective_xform = (node_has_skin && bone_count > 0) ? glm::mat4{1.0f} : node_xform;
        const glm::mat3 upper(effective_xform);
        const float det = glm::determinant(upper);
        const glm::mat3 normal_xform = (std::abs(det) > 1e-6f)
            ? glm::transpose(glm::inverse(upper))
            : glm::mat3{1.0f};

        for (cgltf_size pi = 0; pi < mesh.primitives_count; ++pi) {
            const cgltf_primitive& prim = mesh.primitives[pi];
            if (prim.type != cgltf_primitive_type_triangles) {
                continue;
            }

            const cgltf_accessor* pos_acc = nullptr;
            const cgltf_accessor* norm_acc = nullptr;
            const cgltf_accessor* uv_acc = nullptr;
            const cgltf_accessor* tan_acc = nullptr;
            const cgltf_accessor* joints_acc = nullptr;
            const cgltf_accessor* weights_acc = nullptr;

            for (cgltf_size ai = 0; ai < prim.attributes_count; ++ai) {
                const cgltf_attribute& attr = prim.attributes[ai];
                if (attr.type == cgltf_attribute_type_position) {
                    pos_acc = attr.data;
                } else if (attr.type == cgltf_attribute_type_normal) {
                    norm_acc = attr.data;
                } else if (attr.type == cgltf_attribute_type_texcoord && attr.index == 0) {
                    uv_acc = attr.data;
                } else if (attr.type == cgltf_attribute_type_tangent) {
                    tan_acc = attr.data;
                } else if (attr.type == cgltf_attribute_type_joints && attr.index == 0) {
                    joints_acc = attr.data;
                } else if (attr.type == cgltf_attribute_type_weights && attr.index == 0) {
                    weights_acc = attr.data;
                }
            }

            if (!pos_acc || pos_acc->count == 0) {
                continue;
            }

            const std::size_t vcount = static_cast<std::size_t>(pos_acc->count);
            std::vector<std::uint32_t> indices;
            if (prim.indices && prim.indices->count > 0) {
                indices.resize(static_cast<std::size_t>(prim.indices->count));
                for (std::size_t ii = 0; ii < indices.size(); ++ii) {
                    indices[ii] = static_cast<std::uint32_t>(cgltf_accessor_read_index(prim.indices, ii));
                }
            } else {
                indices.resize(vcount);
                for (std::size_t ii = 0; ii < vcount; ++ii) {
                    indices[ii] = static_cast<std::uint32_t>(ii);
                }
            }
            if (indices.size() < 3) {
                continue;
            }

            const bool prim_skinned =
                (bone_count > 0) && (joints_acc != nullptr) && (weights_acc != nullptr);

            auto fill_base_vertex = [&](auto& v, std::size_t vi) {
                float p[3]{};
                cgltf_accessor_read_float(pos_acc, vi, p, 3);
                const glm::vec4 wp = effective_xform * glm::vec4{p[0], p[1], p[2], 1.0f};
                v.position = glm::vec3{wp.x, wp.y, wp.z};
                min_bound = glm::min(min_bound, v.position);
                max_bound = glm::max(max_bound, v.position);

                if (norm_acc && vi < norm_acc->count) {
                    float n[3]{0.0f, 1.0f, 0.0f};
                    cgltf_accessor_read_float(norm_acc, vi, n, 3);
                    const glm::vec3 wn = normal_xform * glm::vec3{n[0], n[1], n[2]};
                    const float nlen = glm::length(wn);
                    v.normal = (nlen > 1e-6f) ? (wn / nlen) : glm::vec3{0.0f, 1.0f, 0.0f};
                }
                if (uv_acc && vi < uv_acc->count) {
                    float uv[2]{};
                    cgltf_accessor_read_float(uv_acc, vi, uv, 2);
                    v.uv = glm::vec2{uv[0], uv[1]};
                }
                if (tan_acc && vi < tan_acc->count) {
                    float t[4]{1.0f, 0.0f, 0.0f, 1.0f};
                    cgltf_accessor_read_float(tan_acc, vi, t, 4);
                    const glm::vec3 wt = upper * glm::vec3{t[0], t[1], t[2]};
                    const float tlen = glm::length(wt);
                    v.tangent = glm::vec4{
                        (tlen > 1e-6f) ? (wt / tlen) : glm::vec3{1.0f, 0.0f, 0.0f},
                        (t[3] < 0.0f) ? -1.0f : 1.0f,
                    };
                }
            };

            GpuPrimitive gpu_prim;
            bool uploaded = false;
            if (prim_skinned) {
                std::vector<SkinnedPbrVertex> vertices(vcount);
                for (std::size_t vi = 0; vi < vcount; ++vi) {
                    SkinnedPbrVertex& v = vertices[vi];
                    fill_base_vertex(v, vi);

                    cgltf_uint raw_j[4]{};
                    float w[4]{1.0f, 0.0f, 0.0f, 0.0f};
                    if (vi < joints_acc->count) {
                        cgltf_accessor_read_uint(joints_acc, vi, raw_j, 4);
                    }
                    if (vi < weights_acc->count) {
                        cgltf_accessor_read_float(weights_acc, vi, w, 4);
                    }
                    for (int k = 0; k < 4; ++k) {
                        w[k] = std::max(0.0f, std::isfinite(w[k]) ? w[k] : 0.0f);
                    }
                    const float wsum = w[0] + w[1] + w[2] + w[3];
                    if (wsum > 1e-6f) {
                        const float inv = 1.0f / wsum;
                        for (int k = 0; k < 4; ++k) {
                            w[k] *= inv;
                        }
                    } else {
                        w[0] = 1.0f;
                        w[1] = w[2] = w[3] = 0.0f;
                    }
                    for (int k = 0; k < 4; ++k) {
                        const std::size_t rj = (raw_j[k] < bone_count) ? static_cast<std::size_t>(raw_j[k]) : 0u;
                        v.joints[k] = (w[k] > 0.0f)
                            ? static_cast<std::uint32_t>(skin_map.raw_to_topo[rj])
                            : 0u;
                        v.weights[k] = w[k];
                    }
                }
                if (!norm_acc) {
                    compute_fallback_normals(vertices, indices);
                }
                if (!tan_acc) {
                    compute_fallback_tangents(vertices, indices);
                }
                uploaded = upload_skinned_primitive_gpu(vertices, indices, gpu_prim);
                if (uploaded) {
                    out_model.has_skin = true;
                }
            } else {
                std::vector<PbrMeshVertex> vertices(vcount);
                for (std::size_t vi = 0; vi < vcount; ++vi) {
                    fill_base_vertex(vertices[vi], vi);
                }
                if (!norm_acc) {
                    compute_fallback_normals(vertices, indices);
                }
                if (!tan_acc) {
                    compute_fallback_tangents(vertices, indices);
                }
                uploaded = upload_static_primitive_gpu(vertices, indices, gpu_prim);
            }

            if (!uploaded) {
                continue;
            }

            if (prim.material) {
                const cgltf_material& mat = *prim.material;
                if (mat.has_pbr_metallic_roughness) {
                    const auto& pbr = mat.pbr_metallic_roughness;
                    gpu_prim.base_color_factor = glm::vec4{
                        pbr.base_color_factor[0],
                        pbr.base_color_factor[1],
                        pbr.base_color_factor[2],
                        pbr.base_color_factor[3],
                    };
                    gpu_prim.metallic_factor = pbr.metallic_factor;
                    gpu_prim.roughness_factor = pbr.roughness_factor;
                    gpu_prim.albedo_tex = load_or_reuse_texture(
                        pbr.base_color_texture, true, base_dir, tex_cache, out_model.textures);
                    gpu_prim.metallic_roughness_tex = load_or_reuse_texture(
                        pbr.metallic_roughness_texture, false, base_dir, tex_cache, out_model.textures);
                }
                gpu_prim.normal_tex = load_or_reuse_texture(
                    mat.normal_texture, false, base_dir, tex_cache, out_model.textures);
            }

            out_model.total_triangles += gpu_prim.index_count / 3u;
            out_model.total_vram_bytes += gpu_prim.vram_bytes;
            out_model.primitives.push_back(std::move(gpu_prim));
        }
    };

    bool imported_any_node_mesh = false;
    for (cgltf_size ni = 0; ni < guard.data->nodes_count; ++ni) {
        const cgltf_node& node = guard.data->nodes[ni];
        if (!node.mesh) {
            continue;
        }
        imported_any_node_mesh = true;
        cgltf_float mat_raw[16]{};
        cgltf_node_transform_world(&node, mat_raw);
        import_mesh(*node.mesh, glm::make_mat4(mat_raw), node.skin != nullptr);
    }

    if (!imported_any_node_mesh) {
        for (cgltf_size mi = 0; mi < guard.data->meshes_count; ++mi) {
            import_mesh(guard.data->meshes[mi], glm::mat4{1.0f}, bone_count > 0);
        }
    }

    if (out_model.primitives.empty()) {
        out_model.destroy();
        out_error = "No valid triangle primitives found in glTF asset";
        return false;
    }

    for (const auto& tex : out_model.textures) {
        out_model.total_vram_bytes += tex.vram_bytes();
    }
    out_model.aabb_min = min_bound;
    out_model.aabb_max = max_bound;
    return true;
}

}  // namespace irige::assets
