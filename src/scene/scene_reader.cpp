#include "scene/scene_serializer.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "irige/c_api.h"
#include "scene/scene_parse_helpers.hpp"

namespace irige::scene {

namespace {

enum class SectionKind {
    None,
    Header,
    Camera,
    Sun,
    Terrain,
    Swarm,
    Node,
};

bool apply_node_property(SceneNode& node, std::string_view key, std::string_view val) {
    using namespace detail;
    bool ok = true;
    if (key == "active") ok = parse_bool_val(val, node.active);
    else if (key == "position") ok = parse_vec3_val(val, node.transform.position);
    else if (key == "rotation_deg") ok = parse_vec3_val(val, node.transform.rotation_deg);
    else if (key == "scale") ok = parse_vec3_val(val, node.transform.scale);
    else if (key == "script_enabled") ok = parse_bool_val(val, node.script_enabled);
    else if (key == "script_path") {
        std::string s;
        ok = parse_quoted_or_raw(val, s);
        if (ok) Scene::set_node_script(node, s);
    } else if (key == "asset_path") {
        std::string s;
        ok = parse_quoted_or_raw(val, s);
        if (ok) Scene::set_node_asset(node, s);
    }
    else if (key == "albedo_tint") ok = parse_vec3_val(val, node.albedo_tint);
    else if (key == "metallic_scale") ok = parse_float_val(val, node.metallic_scale);
    else if (key == "roughness_scale") ok = parse_float_val(val, node.roughness_scale);
    else if (key == "cast_shadows") ok = parse_bool_val(val, node.cast_shadows);
    else if (key == "capsule_radius") ok = parse_float_val(val, node.character.capsule_radius);
    else if (key == "capsule_height") ok = parse_float_val(val, node.character.capsule_height);
    else if (key == "move_speed") ok = parse_float_val(val, node.character.move_speed);
    else if (key == "sprint_speed") ok = parse_float_val(val, node.character.sprint_speed);
    else if (key == "jump_velocity") ok = parse_float_val(val, node.character.jump_velocity);
    else if (key == "gravity") ok = parse_float_val(val, node.character.gravity);
    else if (key == "max_slope_deg") ok = parse_float_val(val, node.character.max_slope_deg);
    else if (key == "follow_camera") ok = parse_bool_val(val, node.character.follow_camera);
    else if (key == "arm_length") ok = parse_float_val(val, node.character.arm_length);
    else if (key == "pivot_height") ok = parse_float_val(val, node.character.pivot_height);
    else if (key == "shoulder_offset") ok = parse_float_val(val, node.character.shoulder_offset);
    else if (key == "lag_speed") ok = parse_float_val(val, node.character.lag_speed);
    else if (key == "audio_path") {
        std::string s;
        ok = parse_quoted_or_raw(val, s);
        if (ok) Scene::set_node_audio(node, s);
    }
    else if (key == "volume") ok = parse_float_val(val, node.audio.volume);
    else if (key == "pitch") ok = parse_float_val(val, node.audio.pitch);
    else if (key == "min_distance") ok = parse_float_val(val, node.audio.min_distance);
    else if (key == "max_distance") ok = parse_float_val(val, node.audio.max_distance);
    else if (key == "spatialized") ok = parse_bool_val(val, node.audio.spatialized);
    else if (key == "looping") ok = parse_bool_val(val, node.audio.looping);
    else if (key == "autoplay") ok = parse_bool_val(val, node.audio.autoplay);
    else if (key == "anim_clip") ok = parse_i32_val(val, node.animation.clip_index);
    else if (key == "anim_speed") ok = parse_float_val(val, node.animation.playback_speed);
    else if (key == "anim_crossfade") ok = parse_float_val(val, node.animation.crossfade_duration);
    else if (key == "anim_looping") ok = parse_bool_val(val, node.animation.looping);
    else if (key == "anim_playing") ok = parse_bool_val(val, node.animation.playing);

    if (ok && node.type == NodeType::CharacterBody3D) {
        node.character_state.position[0] = node.transform.position.x;
        node.character_state.position[1] = node.transform.position.y;
        node.character_state.position[2] = node.transform.position.z;
    }
    return ok;
}

}  // namespace

bool SceneSerializer::deserialize_from_string(
    std::string_view text,
    Scene& out_scene,
    Camera& out_camera,
    std::string& out_error) {
    using namespace detail;
    out_error.clear();
    if (text.empty()) {
        out_error = "Scene file is empty";
        return false;
    }

    Scene parsed_scene;
    parsed_scene.clear_empty();
    Camera parsed_camera{};
    std::vector<std::string> node_rel_paths;
    std::vector<NodeId> node_ids;

    bool saw_header = false;
    SectionKind section = SectionKind::None;
    NodeId current_node_id = kInvalidNodeId;
    int line_no = 0;

    std::size_t cursor = 0;
    while (cursor <= text.size()) {
        const std::size_t next_nl = text.find('\n', cursor);
        const std::string_view raw_line = (next_nl == std::string_view::npos)
            ? text.substr(cursor)
            : text.substr(cursor, next_nl - cursor);
        cursor = (next_nl == std::string_view::npos) ? (text.size() + 1) : (next_nl + 1);
        ++line_no;

        const std::string_view line = trim_view(raw_line);
        if (line.empty() || line[0] == '#' || line[0] == ';') {
            continue;
        }

        if (line.front() == '[') {
            if (line.back() != ']') {
                out_error = "Malformed section header at line " + std::to_string(line_no);
                return false;
            }
            const std::string_view inner = trim_view(line.substr(1, line.size() - 2));
            if (inner.rfind("irige_scene", 0) == 0) {
                std::string fmt_str;
                std::uint32_t fmt = 0;
                if (!extract_header_attr(inner, "format", fmt_str) ||
                    !parse_u32_val(fmt_str, fmt) ||
                    fmt != static_cast<std::uint32_t>(kFormatVersion)) {
                    out_error = "Unsupported or missing irige_scene format version";
                    return false;
                }
                saw_header = true;
                section = SectionKind::Header;
                current_node_id = kInvalidNodeId;
            } else if (inner == "camera") {
                section = SectionKind::Camera;
                current_node_id = kInvalidNodeId;
            } else if (inner == "sun") {
                section = SectionKind::Sun;
                current_node_id = kInvalidNodeId;
            } else if (inner == "terrain") {
                section = SectionKind::Terrain;
                current_node_id = kInvalidNodeId;
            } else if (inner == "swarm") {
                section = SectionKind::Swarm;
                current_node_id = kInvalidNodeId;
            } else if (inner.rfind("node", 0) == 0) {
                if (!saw_header) {
                    out_error = "Missing [irige_scene format=1] header before [node]";
                    return false;
                }
                std::string node_name;
                std::string type_str;
                std::string parent_str;
                if (!extract_header_attr(inner, "name", node_name) ||
                    !extract_header_attr(inner, "type", type_str)) {
                    out_error = "Node missing name or type at line " + std::to_string(line_no);
                    return false;
                }
                extract_header_attr(inner, "parent", parent_str);

                NodeType ntype = NodeType::Empty;
                if (!parse_node_type_val(type_str, ntype)) {
                    out_error = "Unknown node type '" + type_str + "' at line " + std::to_string(line_no);
                    return false;
                }

                NodeId parent_id = kInvalidNodeId;
                std::string rel_path;
                if (ntype == NodeType::Root) {
                    if (parsed_scene.root_id() != kInvalidNodeId) {
                        out_error = "Duplicate Root node at line " + std::to_string(line_no);
                        return false;
                    }
                    rel_path = "";
                } else {
                    const SceneNode* root = parsed_scene.find_node(parsed_scene.root_id());
                    const std::string_view root_name = root ? std::string_view(root->name) : std::string_view("Root");
                    if (parent_str.empty() || parent_str == "." || parent_str == root_name) {
                        parent_id = parsed_scene.root_id();
                        rel_path = node_name;
                    } else {
                        for (std::size_t idx = 0; idx < node_rel_paths.size(); ++idx) {
                            if (node_rel_paths[idx] == parent_str) {
                                parent_id = node_ids[idx];
                                break;
                            }
                        }
                        if (parent_id == kInvalidNodeId) {
                            if (const SceneNode* by_name = parsed_scene.find_node_by_name(parent_str)) {
                                parent_id = by_name->id;
                            } else {
                                parent_id = parsed_scene.root_id();
                            }
                        }
                        rel_path = parent_str + "/" + node_name;
                    }
                }

                const NodeId created = parsed_scene.add_node(node_name, ntype, parent_id);
                if (created == kInvalidNodeId) {
                    out_error = "Failed to add node '" + node_name + "' (capacity or hierarchy error)";
                    return false;
                }
                node_ids.push_back(created);
                node_rel_paths.push_back(std::move(rel_path));
                current_node_id = created;
                section = SectionKind::Node;
            } else {
                out_error = "Unknown section '[" + std::string(inner) + "]' at line " + std::to_string(line_no);
                return false;
            }
            continue;
        }

        if (!saw_header) {
            out_error = "Missing [irige_scene format=1] header";
            return false;
        }

        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) {
            out_error = "Expected 'key = value' at line " + std::to_string(line_no);
            return false;
        }
        const std::string_view key = trim_view(line.substr(0, eq));
        const std::string_view val = trim_view(line.substr(eq + 1));

        bool ok = true;
        if (section == SectionKind::Camera) {
            if (key == "position") ok = parse_vec3_val(val, parsed_camera.position);
            else if (key == "yaw_deg") ok = parse_float_val(val, parsed_camera.yaw_deg);
            else if (key == "pitch_deg") ok = parse_float_val(val, parsed_camera.pitch_deg);
            else if (key == "fov_deg") ok = parse_float_val(val, parsed_camera.fov_deg);
            else if (key == "move_speed") ok = parse_float_val(val, parsed_camera.move_speed);
            else if (key == "clamp_to_terrain") ok = parse_bool_val(val, parsed_camera.clamp_to_terrain);
        } else if (section == SectionKind::Sun) {
            SunSettings& sun = parsed_scene.sun();
            if (key == "azimuth_rad") ok = parse_float_val(val, sun.azimuth_rad);
            else if (key == "elevation_deg") ok = parse_float_val(val, sun.elevation_deg);
            else if (key == "intensity") ok = parse_float_val(val, sun.intensity);
            else if (key == "color") ok = parse_vec3_val(val, sun.color);
            else if (key == "fog_density") ok = parse_float_val(val, sun.fog_density);
            else if (key == "cast_shadows") ok = parse_bool_val(val, sun.cast_shadows);
            else if (key == "shadow_resolution") {
                std::uint32_t r = 2048u;
                ok = parse_u32_val(val, r);
                if (ok) sun.shadow_resolution = sanitize_shadow_res(r);
            }
            else if (key == "shadow_radius") ok = parse_float_val(val, sun.shadow_radius);
            else if (key == "shadow_bias") ok = parse_float_val(val, sun.shadow_bias);
            else if (key == "csm_lambda") {
                ok = parse_float_val(val, sun.csm_lambda);
                if (ok) sun.csm_lambda = std::clamp(sun.csm_lambda, 0.0f, 1.0f);
            } else if (key == "sky_turbidity") {
                ok = parse_float_val(val, sun.sky_turbidity);
                if (ok) sun.sky_turbidity = std::clamp(sun.sky_turbidity, 1.0f, 12.0f);
            } else if (key == "atmosphere_density") {
                ok = parse_float_val(val, sun.atmosphere_density);
                if (ok) sun.atmosphere_density = std::clamp(sun.atmosphere_density, 0.05f, 4.0f);
            } else if (key == "ibl_intensity") {
                ok = parse_float_val(val, sun.ibl_intensity);
                if (ok) sun.ibl_intensity = std::clamp(sun.ibl_intensity, 0.0f, 4.0f);
            } else if (key == "debug_cascades") {
                ok = parse_bool_val(val, sun.debug_cascades);
            }
        } else if (section == SectionKind::Terrain) {
            TerrainSettings& ts = parsed_scene.terrain();
            if (key == "quality") ok = parse_quality_val(val, ts.quality);
            else if (key == "world_size") ok = parse_float_val(val, ts.world_size);
            else if (key == "max_height") ok = parse_float_val(val, ts.max_height);
            else if (key == "seed") ok = parse_u32_val(val, ts.seed);
            else if (key == "octaves") {
                std::uint32_t oct = 4u;
                ok = parse_u32_val(val, oct);
                if (ok) ts.octaves = std::clamp(oct, 1u, 8u);
            }
        } else if (section == SectionKind::Swarm) {
            SwarmSettings& sw = parsed_scene.swarm();
            if (key == "entity_count") {
                std::uint32_t cnt = 0u;
                ok = parse_u32_val(val, cnt);
                if (ok) sw.entity_count = std::min<std::uint32_t>(cnt, IRIGE_ECS_MAX_ENTITIES);
            }
            else if (key == "frustum_culling") ok = parse_bool_val(val, sw.frustum_culling);
            else if (key == "use_gpu_culling") ok = parse_bool_val(val, sw.use_gpu_culling);
            else if (key == "lod1_distance") {
                ok = parse_float_val(val, sw.lod1_distance);
                if (ok) sw.lod1_distance = std::max(1.0f, sw.lod1_distance);
            }
            else if (key == "lod2_distance") {
                ok = parse_float_val(val, sw.lod2_distance);
                if (ok) sw.lod2_distance = std::max(sw.lod1_distance, sw.lod2_distance);
            }
            else if (key == "sim_speed") ok = parse_float_val(val, sw.sim_speed);
            else if (key == "spawn_seed") ok = parse_u32_val(val, sw.spawn_seed);
        } else if (section == SectionKind::Node) {
            SceneNode* node = parsed_scene.find_node(current_node_id);
            if (!node) {
                out_error = "Internal parser state error at line " + std::to_string(line_no);
                return false;
            }
            ok = apply_node_property(*node, key, val);
        } else {
            out_error = "Property outside section at line " + std::to_string(line_no);
            return false;
        }

        if (!ok) {
            out_error = "Invalid value for '" + std::string(key) + "' at line " + std::to_string(line_no);
            return false;
        }
    }

    if (!saw_header || parsed_scene.root_id() == kInvalidNodeId) {
        out_error = "Scene file missing required [irige_scene] header or Root node";
        return false;
    }

    parsed_scene.resolve_role_ids();
    out_scene = parsed_scene;
    out_camera = parsed_camera;
    return true;
}

bool SceneSerializer::load(
    const std::filesystem::path& path,
    Scene& out_scene,
    Camera& out_camera,
    std::string& out_error) {
    out_error.clear();
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || !std::filesystem::is_regular_file(path, ec)) {
        out_error = "Scene file not found: " + path.string();
        return false;
    }

    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        out_error = "Could not open scene file for reading: " + path.string();
        return false;
    }

    std::ostringstream buffer;
    buffer << ifs.rdbuf();
    return deserialize_from_string(buffer.str(), out_scene, out_camera, out_error);
}

}  // namespace irige::scene
