#include "scene/scene_serializer.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "irige/c_api.h"

namespace irige::scene {

namespace {

std::string_view trim_view(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

std::string escape_quoted(std::string_view src) {
    std::string out;
    out.reserve(src.size() + 4);
    for (const char ch : src) {
        if (ch == '\\' || ch == '"') {
            out.push_back('\\');
        }
        out.push_back(ch);
    }
    return out;
}

bool parse_quoted_or_raw(std::string_view val, std::string& out_str) {
    val = trim_view(val);
    if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
        val.remove_prefix(1);
        val.remove_suffix(1);
        out_str.clear();
        out_str.reserve(val.size());
        for (std::size_t i = 0; i < val.size(); ++i) {
            if (val[i] == '\\' && i + 1 < val.size()) {
                ++i;
            }
            out_str.push_back(val[i]);
        }
        return true;
    }
    out_str.assign(val);
    return true;
}

bool parse_bool_val(std::string_view val, bool& out_val) noexcept {
    val = trim_view(val);
    if (val == "true" || val == "1") {
        out_val = true;
        return true;
    }
    if (val == "false" || val == "0") {
        out_val = false;
        return true;
    }
    return false;
}

bool parse_float_val(std::string_view val, float& out_val) noexcept {
    val = trim_view(val);
    if (val.empty()) {
        return false;
    }
    std::string tmp(val);
    char* end = nullptr;
    const float parsed = std::strtof(tmp.c_str(), &end);
    if (end == tmp.c_str() || *end != '\0' || !std::isfinite(parsed)) {
        return false;
    }
    out_val = parsed;
    return true;
}

bool parse_u32_val(std::string_view val, std::uint32_t& out_val) noexcept {
    val = trim_view(val);
    if (val.empty()) {
        return false;
    }
    std::uint32_t parsed = 0;
    const auto [ptr, ec] = std::from_chars(val.data(), val.data() + val.size(), parsed);
    if (ec != std::errc{} || ptr != val.data() + val.size()) {
        return false;
    }
    out_val = parsed;
    return true;
}

bool parse_i32_val(std::string_view val, std::int32_t& out_val) noexcept {
    val = trim_view(val);
    if (val.empty()) {
        return false;
    }
    std::int32_t parsed = 0;
    const auto [ptr, ec] = std::from_chars(val.data(), val.data() + val.size(), parsed);
    if (ec != std::errc{} || ptr != val.data() + val.size()) {
        return false;
    }
    out_val = parsed;
    return true;
}

bool parse_vec3_val(std::string_view val, glm::vec3& out_vec) noexcept {
    const std::size_t c1 = val.find(',');
    if (c1 == std::string_view::npos) {
        return false;
    }
    const std::size_t c2 = val.find(',', c1 + 1);
    if (c2 == std::string_view::npos) {
        return false;
    }
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    if (!parse_float_val(val.substr(0, c1), x) ||
        !parse_float_val(val.substr(c1 + 1, c2 - c1 - 1), y) ||
        !parse_float_val(val.substr(c2 + 1), z)) {
        return false;
    }
    out_vec = glm::vec3{x, y, z};
    return true;
}

bool parse_quality_val(std::string_view val, rhi::QualityPreset& out_q) noexcept {
    val = trim_view(val);
    if (val == "Low") {
        out_q = rhi::QualityPreset::Low;
        return true;
    }
    if (val == "Medium") {
        out_q = rhi::QualityPreset::Medium;
        return true;
    }
    if (val == "High") {
        out_q = rhi::QualityPreset::High;
        return true;
    }
    if (val == "Ultra") {
        out_q = rhi::QualityPreset::Ultra;
        return true;
    }
    return false;
}

bool parse_node_type_val(std::string_view val, NodeType& out_type) noexcept {
    val = trim_view(val);
    if (val == "Root") {
        out_type = NodeType::Root;
        return true;
    }
    if (val == "Camera3D" || val == "Camera") {
        out_type = NodeType::Camera;
        return true;
    }
    if (val == "SunLight" || val == "DirectionalLight") {
        out_type = NodeType::DirectionalLight;
        return true;
    }
    if (val == "Terrain") {
        out_type = NodeType::Terrain;
        return true;
    }
    if (val == "EntitySwarm") {
        out_type = NodeType::EntitySwarm;
        return true;
    }
    if (val == "MeshInstance") {
        out_type = NodeType::MeshInstance;
        return true;
    }
    if (val == "CharacterBody3D") {
        out_type = NodeType::CharacterBody3D;
        return true;
    }
    if (val == "AudioSource3D" || val == "AudioStreamPlayer3D") {
        out_type = NodeType::AudioSource3D;
        return true;
    }
    if (val == "Node3D" || val == "Empty") {
        out_type = NodeType::Empty;
        return true;
    }
    return false;
}

bool extract_header_attr(std::string_view header, std::string_view key, std::string& out_val) {
    std::string pattern(key);
    pattern.push_back('=');
    std::size_t pos = header.find(pattern);
    while (pos != std::string_view::npos) {
        if (pos == 0 || header[pos - 1] == ' ' || header[pos - 1] == '\t') {
            std::string_view rest = header.substr(pos + pattern.size());
            rest = trim_view(rest);
            if (!rest.empty() && rest.front() == '"') {
                std::string unescaped;
                std::size_t i = 1;
                while (i < rest.size()) {
                    if (rest[i] == '\\' && i + 1 < rest.size()) {
                        unescaped.push_back(rest[i + 1]);
                        i += 2;
                    } else if (rest[i] == '"') {
                        out_val = std::move(unescaped);
                        return true;
                    } else {
                        unescaped.push_back(rest[i]);
                        ++i;
                    }
                }
                return false;
            }
            const std::size_t sp = rest.find_first_of(" \t]");
            out_val.assign(rest.substr(0, sp));
            return true;
        }
        pos = header.find(pattern, pos + 1);
    }
    return false;
}

std::string build_node_parent_path(const Scene& scene, NodeId parent_id) {
    if (parent_id == kInvalidNodeId) {
        return "";
    }
    if (parent_id == scene.root_id()) {
        if (const SceneNode* root = scene.find_node(scene.root_id())) {
            return root->name;
        }
        return "Root";
    }

    std::array<std::string_view, kMaxSceneNodes> chain{};
    std::size_t depth = 0;
    const SceneNode* curr = scene.find_node(parent_id);
    while (curr && depth < kMaxSceneNodes) {
        if (curr->id == scene.root_id()) {
            break;
        }
        chain[depth++] = curr->name;
        if (curr->parent_id == kInvalidNodeId || curr->parent_id == curr->id) {
            break;
        }
        curr = scene.find_node(curr->parent_id);
    }
    std::string path;
    for (std::size_t i = depth; i > 0; --i) {
        if (!path.empty()) {
            path.push_back('/');
        }
        path.append(chain[i - 1]);
    }
    return path;
}

void collect_nodes_preorder(
    const Scene& scene,
    NodeId id,
    std::vector<const SceneNode*>& out_list) {
    const SceneNode* node = scene.find_node(id);
    if (!node) {
        return;
    }
    out_list.push_back(node);
    for (const SceneNode& candidate : scene.nodes()) {
        if (candidate.parent_id == id && candidate.id != id) {
            collect_nodes_preorder(scene, candidate.id, out_list);
        }
    }
}

std::uint32_t sanitize_shadow_res(std::uint32_t res) noexcept {
    if (res <= 1024u) return 1024u;
    if (res <= 2048u) return 2048u;
    return 4096u;
}

}  // namespace

std::string SceneSerializer::serialize_to_string(
    const Scene& scene,
    const Camera& camera) {
    std::ostringstream oss;
    oss << "[irige_scene format=" << kFormatVersion << "]\n\n";

    oss << "[camera]\n";
    oss << "position = " << camera.position.x << ", " << camera.position.y << ", " << camera.position.z << "\n";
    oss << "yaw_deg = " << camera.yaw_deg << "\n";
    oss << "pitch_deg = " << camera.pitch_deg << "\n";
    oss << "fov_deg = " << camera.fov_deg << "\n";
    oss << "move_speed = " << camera.move_speed << "\n";
    oss << "clamp_to_terrain = " << (camera.clamp_to_terrain ? "true" : "false") << "\n\n";

    const SunSettings& sun = scene.sun();
    oss << "[sun]\n";
    oss << "azimuth_rad = " << sun.azimuth_rad << "\n";
    oss << "elevation_deg = " << sun.elevation_deg << "\n";
    oss << "intensity = " << sun.intensity << "\n";
    oss << "color = " << sun.color.x << ", " << sun.color.y << ", " << sun.color.z << "\n";
    oss << "fog_density = " << sun.fog_density << "\n";
    oss << "cast_shadows = " << (sun.cast_shadows ? "true" : "false") << "\n";
    oss << "shadow_resolution = " << sun.shadow_resolution << "\n";
    oss << "shadow_radius = " << sun.shadow_radius << "\n";
    oss << "shadow_bias = " << sun.shadow_bias << "\n\n";

    const TerrainSettings& ts = scene.terrain();
    oss << "[terrain]\n";
    oss << "quality = " << rhi::quality_preset_name(ts.quality) << "\n";
    oss << "world_size = " << ts.world_size << "\n";
    oss << "max_height = " << ts.max_height << "\n";
    oss << "seed = " << ts.seed << "\n";
    oss << "octaves = " << ts.octaves << "\n\n";

    const SwarmSettings& sw = scene.swarm();
    oss << "[swarm]\n";
    oss << "entity_count = " << sw.entity_count << "\n";
    oss << "frustum_culling = " << (sw.frustum_culling ? "true" : "false") << "\n";
    oss << "sim_speed = " << sw.sim_speed << "\n";
    oss << "spawn_seed = " << sw.spawn_seed << "\n";

    std::vector<const SceneNode*> ordered;
    ordered.reserve(scene.node_count());
    collect_nodes_preorder(scene, scene.root_id(), ordered);

    for (const SceneNode* node : ordered) {
        const std::string parent_path = build_node_parent_path(scene, node->parent_id);
        oss << "\n[node name=\"" << escape_quoted(node->name)
            << "\" type=\"" << node_type_label(node->type)
            << "\" parent=\"" << escape_quoted(parent_path) << "\"]\n";
        oss << "active = " << (node->active ? "true" : "false") << "\n";
        oss << "position = " << node->transform.position.x << ", " << node->transform.position.y << ", "
            << node->transform.position.z << "\n";
        oss << "rotation_deg = " << node->transform.rotation_deg.x << ", " << node->transform.rotation_deg.y << ", "
            << node->transform.rotation_deg.z << "\n";
        oss << "scale = " << node->transform.scale.x << ", " << node->transform.scale.y << ", "
            << node->transform.scale.z << "\n";
        oss << "script_enabled = " << (node->script_enabled ? "true" : "false") << "\n";
        if (node->script_path[0] != '\0') {
            oss << "script_path = \"" << escape_quoted(node->script_path) << "\"\n";
        }
        if (node->type == NodeType::MeshInstance) {
            if (node->asset_path[0] != '\0') {
                oss << "asset_path = \"" << escape_quoted(node->asset_path) << "\"\n";
            }
            oss << "albedo_tint = " << node->albedo_tint.x << ", " << node->albedo_tint.y << ", "
                << node->albedo_tint.z << "\n";
            oss << "metallic_scale = " << node->metallic_scale << "\n";
            oss << "roughness_scale = " << node->roughness_scale << "\n";
            oss << "cast_shadows = " << (node->cast_shadows ? "true" : "false") << "\n";
        }
        if (node->type == NodeType::CharacterBody3D) {
            if (node->asset_path[0] != '\0') {
                oss << "asset_path = \"" << escape_quoted(node->asset_path) << "\"\n";
            }
            const CharacterSettings& ch = node->character;
            oss << "capsule_radius = " << ch.capsule_radius << "\n";
            oss << "capsule_height = " << ch.capsule_height << "\n";
            oss << "move_speed = " << ch.move_speed << "\n";
            oss << "sprint_speed = " << ch.sprint_speed << "\n";
            oss << "jump_velocity = " << ch.jump_velocity << "\n";
            oss << "gravity = " << ch.gravity << "\n";
            oss << "max_slope_deg = " << ch.max_slope_deg << "\n";
            oss << "follow_camera = " << (ch.follow_camera ? "true" : "false") << "\n";
            oss << "arm_length = " << ch.arm_length << "\n";
            oss << "pivot_height = " << ch.pivot_height << "\n";
            oss << "shoulder_offset = " << ch.shoulder_offset << "\n";
            oss << "lag_speed = " << ch.lag_speed << "\n";
            oss << "albedo_tint = " << node->albedo_tint.x << ", " << node->albedo_tint.y << ", "
                << node->albedo_tint.z << "\n";
            oss << "cast_shadows = " << (node->cast_shadows ? "true" : "false") << "\n";
        }
        if (node->type == NodeType::MeshInstance || node->type == NodeType::CharacterBody3D) {
            const AnimationSettings& anim = node->animation;
            oss << "anim_clip = " << anim.clip_index << "\n";
            oss << "anim_speed = " << anim.playback_speed << "\n";
            oss << "anim_crossfade = " << anim.crossfade_duration << "\n";
            oss << "anim_looping = " << (anim.looping ? "true" : "false") << "\n";
            oss << "anim_playing = " << (anim.playing ? "true" : "false") << "\n";
        }
        if (node->type == NodeType::AudioSource3D) {
            const AudioSourceSettings& au = node->audio;
            if (au.audio_path[0] != '\0') {
                oss << "audio_path = \"" << escape_quoted(au.audio_path) << "\"\n";
            }
            oss << "volume = " << au.volume << "\n";
            oss << "pitch = " << au.pitch << "\n";
            oss << "min_distance = " << au.min_distance << "\n";
            oss << "max_distance = " << au.max_distance << "\n";
            oss << "spatialized = " << (au.spatialized ? "true" : "false") << "\n";
            oss << "looping = " << (au.looping ? "true" : "false") << "\n";
            oss << "autoplay = " << (au.autoplay ? "true" : "false") << "\n";
        }
    }

    return oss.str();
}

bool SceneSerializer::deserialize_from_string(
    std::string_view text,
    Scene& out_scene,
    Camera& out_camera,
    std::string& out_error) {
    out_error.clear();
    if (text.empty()) {
        out_error = "Scene file is empty";
        return false;
    }

    enum class SectionKind {
        None,
        Header,
        Camera,
        Sun,
        Terrain,
        Swarm,
        Node,
    };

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
            else if (key == "sim_speed") ok = parse_float_val(val, sw.sim_speed);
            else if (key == "spawn_seed") ok = parse_u32_val(val, sw.spawn_seed);
        } else if (section == SectionKind::Node) {
            SceneNode* node = parsed_scene.find_node(current_node_id);
            if (!node) {
                out_error = "Internal parser state error at line " + std::to_string(line_no);
                return false;
            }
            if (key == "active") ok = parse_bool_val(val, node->active);
            else if (key == "position") ok = parse_vec3_val(val, node->transform.position);
            else if (key == "rotation_deg") ok = parse_vec3_val(val, node->transform.rotation_deg);
            else if (key == "scale") ok = parse_vec3_val(val, node->transform.scale);
            else if (key == "script_enabled") ok = parse_bool_val(val, node->script_enabled);
            else if (key == "script_path") {
                std::string s;
                ok = parse_quoted_or_raw(val, s);
                if (ok) Scene::set_node_script(*node, s);
            } else if (key == "asset_path") {
                std::string s;
                ok = parse_quoted_or_raw(val, s);
                if (ok) Scene::set_node_asset(*node, s);
            }
            else if (key == "albedo_tint") ok = parse_vec3_val(val, node->albedo_tint);
            else if (key == "metallic_scale") ok = parse_float_val(val, node->metallic_scale);
            else if (key == "roughness_scale") ok = parse_float_val(val, node->roughness_scale);
            else if (key == "cast_shadows") ok = parse_bool_val(val, node->cast_shadows);
            else if (key == "capsule_radius") ok = parse_float_val(val, node->character.capsule_radius);
            else if (key == "capsule_height") ok = parse_float_val(val, node->character.capsule_height);
            else if (key == "move_speed") ok = parse_float_val(val, node->character.move_speed);
            else if (key == "sprint_speed") ok = parse_float_val(val, node->character.sprint_speed);
            else if (key == "jump_velocity") ok = parse_float_val(val, node->character.jump_velocity);
            else if (key == "gravity") ok = parse_float_val(val, node->character.gravity);
            else if (key == "max_slope_deg") ok = parse_float_val(val, node->character.max_slope_deg);
            else if (key == "follow_camera") ok = parse_bool_val(val, node->character.follow_camera);
            else if (key == "arm_length") ok = parse_float_val(val, node->character.arm_length);
            else if (key == "pivot_height") ok = parse_float_val(val, node->character.pivot_height);
            else if (key == "shoulder_offset") ok = parse_float_val(val, node->character.shoulder_offset);
            else if (key == "lag_speed") ok = parse_float_val(val, node->character.lag_speed);
            else if (key == "audio_path") {
                std::string s;
                ok = parse_quoted_or_raw(val, s);
                if (ok) Scene::set_node_audio(*node, s);
            }
            else if (key == "volume") ok = parse_float_val(val, node->audio.volume);
            else if (key == "pitch") ok = parse_float_val(val, node->audio.pitch);
            else if (key == "min_distance") ok = parse_float_val(val, node->audio.min_distance);
            else if (key == "max_distance") ok = parse_float_val(val, node->audio.max_distance);
            else if (key == "spatialized") ok = parse_bool_val(val, node->audio.spatialized);
            else if (key == "looping") ok = parse_bool_val(val, node->audio.looping);
            else if (key == "autoplay") ok = parse_bool_val(val, node->audio.autoplay);
            else if (key == "anim_clip") ok = parse_i32_val(val, node->animation.clip_index);
            else if (key == "anim_speed") ok = parse_float_val(val, node->animation.playback_speed);
            else if (key == "anim_crossfade") ok = parse_float_val(val, node->animation.crossfade_duration);
            else if (key == "anim_looping") ok = parse_bool_val(val, node->animation.looping);
            else if (key == "anim_playing") ok = parse_bool_val(val, node->animation.playing);
            if (ok && node->type == NodeType::CharacterBody3D) {
                node->character_state.position[0] = node->transform.position.x;
                node->character_state.position[1] = node->transform.position.y;
                node->character_state.position[2] = node->transform.position.z;
            }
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

bool SceneSerializer::save(
    const std::filesystem::path& path,
    const Scene& scene,
    const Camera& camera,
    std::string& out_error) {
    out_error.clear();
    if (path.empty()) {
        out_error = "Empty scene output path";
        return false;
    }

    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }

    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        out_error = "Could not open scene file for writing: " + path.string();
        return false;
    }

    const std::string data = serialize_to_string(scene, camera);
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    ofs.flush();
    if (!ofs.good()) {
        out_error = "Failed writing scene data to: " + path.string();
        return false;
    }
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
