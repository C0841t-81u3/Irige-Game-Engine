#include "assets/gltf_importer_internal.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <glm/gtc/type_ptr.hpp>

namespace irige::assets {

namespace {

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
            const glm::vec3 up = (std::abs(n.y) < 0.99f)
                ? glm::vec3{0.0f, 1.0f, 0.0f}
                : glm::vec3{1.0f, 0.0f, 0.0f};
            verts[i].tangent = glm::vec4{glm::normalize(glm::cross(up, n)), 1.0f};
        }
    }
}

void import_cgltf_mesh(
    const cgltf_mesh& mesh,
    const glm::mat4& node_xform,
    bool node_has_skin,
    std::size_t bone_count,
    const detail::ExtractedSkinMap& skin_map,
    const std::filesystem::path& base_dir,
    int max_texture_dim,
    std::vector<detail::CachedTexKey>& tex_cache,
    glm::vec3& min_bound,
    glm::vec3& max_bound,
    CpuMeshModel& out_model) {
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

        CpuPrimitive cpu_prim{};
        const std::size_t vcount = static_cast<std::size_t>(pos_acc->count);
        if (prim.indices && prim.indices->count > 0) {
            cpu_prim.indices.resize(static_cast<std::size_t>(prim.indices->count));
            for (std::size_t ii = 0; ii < cpu_prim.indices.size(); ++ii) {
                cpu_prim.indices[ii] = static_cast<std::uint32_t>(cgltf_accessor_read_index(prim.indices, ii));
            }
        } else {
            cpu_prim.indices.resize(vcount);
            for (std::size_t ii = 0; ii < vcount; ++ii) {
                cpu_prim.indices[ii] = static_cast<std::uint32_t>(ii);
            }
        }
        if (cpu_prim.indices.size() < 3) {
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

        if (prim_skinned) {
            cpu_prim.skinned = true;
            cpu_prim.skinned_vertices.resize(vcount);
            for (std::size_t vi = 0; vi < vcount; ++vi) {
                SkinnedPbrVertex& v = cpu_prim.skinned_vertices[vi];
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
                compute_fallback_normals(cpu_prim.skinned_vertices, cpu_prim.indices);
            }
            if (!tan_acc) {
                compute_fallback_tangents(cpu_prim.skinned_vertices, cpu_prim.indices);
            }
            out_model.has_skin = true;
        } else {
            cpu_prim.skinned = false;
            cpu_prim.static_vertices.resize(vcount);
            for (std::size_t vi = 0; vi < vcount; ++vi) {
                fill_base_vertex(cpu_prim.static_vertices[vi], vi);
            }
            if (!norm_acc) {
                compute_fallback_normals(cpu_prim.static_vertices, cpu_prim.indices);
            }
            if (!tan_acc) {
                compute_fallback_tangents(cpu_prim.static_vertices, cpu_prim.indices);
            }
        }

        if (prim.material) {
            const cgltf_material& mat = *prim.material;
            if (mat.has_pbr_metallic_roughness) {
                const auto& pbr = mat.pbr_metallic_roughness;
                cpu_prim.base_color_factor = glm::vec4{
                    pbr.base_color_factor[0],
                    pbr.base_color_factor[1],
                    pbr.base_color_factor[2],
                    pbr.base_color_factor[3],
                };
                cpu_prim.metallic_factor = pbr.metallic_factor;
                cpu_prim.roughness_factor = pbr.roughness_factor;
                cpu_prim.albedo_tex = detail::decode_or_reuse_cpu_texture(
                    pbr.base_color_texture, true, base_dir, max_texture_dim, tex_cache, out_model.textures);
                cpu_prim.metallic_roughness_tex = detail::decode_or_reuse_cpu_texture(
                    pbr.metallic_roughness_texture, false, base_dir, max_texture_dim, tex_cache, out_model.textures);
            }
            cpu_prim.normal_tex = detail::decode_or_reuse_cpu_texture(
                mat.normal_texture, false, base_dir, max_texture_dim, tex_cache, out_model.textures);
        }

        out_model.total_triangles += static_cast<std::uint32_t>(cpu_prim.indices.size() / 3u);
        out_model.primitives.push_back(std::move(cpu_prim));
    }
}

}  // namespace

void CpuMeshModel::clear() noexcept {
    primitives.clear();
    textures.clear();
    skeleton.clear();
    has_skin = false;
    aabb_min = glm::vec3{0.0f};
    aabb_max = glm::vec3{0.0f};
    total_triangles = 0;
}

bool GltfImporter::load_cpu_model(
    const std::filesystem::path& path,
    CpuMeshModel& out_model,
    std::string& out_error,
    int max_texture_dim) {
    out_model.clear();
    out_error.clear();

    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || !std::filesystem::is_regular_file(path, ec)) {
        out_error = "Model file does not exist";
        return false;
    }

    const std::string path_str = path.string();
    cgltf_options options{};
    detail::CgltfGuard guard{};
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

    detail::ExtractedSkinMap skin_map{};
    detail::extract_skeleton_and_animations(*guard.data, out_model.skeleton, skin_map);
    const std::size_t bone_count = out_model.skeleton.bone_count();

    const std::filesystem::path base_dir = path.parent_path();
    std::vector<detail::CachedTexKey> tex_cache;
    glm::vec3 min_bound{std::numeric_limits<float>::max()};
    glm::vec3 max_bound{std::numeric_limits<float>::lowest()};

    bool imported_any_node_mesh = false;
    for (cgltf_size ni = 0; ni < guard.data->nodes_count; ++ni) {
        const cgltf_node& node = guard.data->nodes[ni];
        if (!node.mesh) {
            continue;
        }
        imported_any_node_mesh = true;
        cgltf_float mat_raw[16]{};
        cgltf_node_transform_world(&node, mat_raw);
        import_cgltf_mesh(
            *node.mesh,
            glm::make_mat4(mat_raw),
            node.skin != nullptr,
            bone_count,
            skin_map,
            base_dir,
            max_texture_dim,
            tex_cache,
            min_bound,
            max_bound,
            out_model);
    }

    if (!imported_any_node_mesh) {
        for (cgltf_size mi = 0; mi < guard.data->meshes_count; ++mi) {
            import_cgltf_mesh(
                guard.data->meshes[mi],
                glm::mat4{1.0f},
                bone_count > 0,
                bone_count,
                skin_map,
                base_dir,
                max_texture_dim,
                tex_cache,
                min_bound,
                max_bound,
                out_model);
        }
    }

    if (out_model.primitives.empty()) {
        out_model.clear();
        out_error = "No valid triangle primitives found in glTF asset";
        return false;
    }

    out_model.aabb_min = min_bound;
    out_model.aabb_max = max_bound;
    return true;
}

}  // namespace irige::assets
