#include "assets/gltf_importer_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <glm/gtc/type_ptr.hpp>

namespace irige::assets {

namespace {

void extract_node_bind_trs(
    const cgltf_node& node,
    glm::vec3& out_t,
    glm::quat& out_r,
    glm::vec3& out_s) noexcept {
    if (node.has_matrix) {
        const glm::mat4 m = glm::make_mat4(node.matrix);
        out_t = glm::vec3(m[3]);
        const glm::vec3 c0{m[0]};
        const glm::vec3 c1{m[1]};
        const glm::vec3 c2{m[2]};
        const float sx = std::max(glm::length(c0), 1e-5f);
        const float sy = std::max(glm::length(c1), 1e-5f);
        const float sz = std::max(glm::length(c2), 1e-5f);
        out_s = glm::vec3{sx, sy, sz};
        const glm::mat3 rot_m{c0 / sx, c1 / sy, c2 / sz};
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

}  // namespace

namespace detail {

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

}  // namespace detail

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
    detail::CgltfGuard guard{};
    if (cgltf_parse_file(&options, path_str.c_str(), &guard.data) != cgltf_result_success || !guard.data) {
        out_error = "Failed to parse glTF/GLB container";
        return false;
    }
    if (cgltf_load_buffers(&options, guard.data, path_str.c_str()) != cgltf_result_success) {
        out_error = "Failed to load glTF binary buffers";
        return false;
    }

    detail::ExtractedSkinMap skin_map{};
    detail::extract_skeleton_and_animations(*guard.data, out_skeleton, skin_map);
    return true;
}

}  // namespace irige::assets
