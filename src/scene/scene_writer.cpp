#include "scene/scene_serializer.hpp"

#include <array>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace irige::scene {

namespace {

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

void write_node_block(
    std::ostringstream& oss,
    const Scene& scene,
    const SceneNode& node) {
    const std::string parent_path = build_node_parent_path(scene, node.parent_id);
    oss << "\n[node name=\"" << escape_quoted(node.name)
        << "\" type=\"" << node_type_label(node.type)
        << "\" parent=\"" << escape_quoted(parent_path) << "\"]\n";
    oss << "active = " << (node.active ? "true" : "false") << "\n";
    oss << "position = " << node.transform.position.x << ", " << node.transform.position.y << ", "
        << node.transform.position.z << "\n";
    oss << "rotation_deg = " << node.transform.rotation_deg.x << ", " << node.transform.rotation_deg.y << ", "
        << node.transform.rotation_deg.z << "\n";
    oss << "scale = " << node.transform.scale.x << ", " << node.transform.scale.y << ", "
        << node.transform.scale.z << "\n";
    oss << "script_enabled = " << (node.script_enabled ? "true" : "false") << "\n";
    if (node.script_path[0] != '\0') {
        oss << "script_path = \"" << escape_quoted(node.script_path) << "\"\n";
    }
    if (node.type == NodeType::MeshInstance) {
        if (node.asset_path[0] != '\0') {
            oss << "asset_path = \"" << escape_quoted(node.asset_path) << "\"\n";
        }
        oss << "albedo_tint = " << node.albedo_tint.x << ", " << node.albedo_tint.y << ", "
            << node.albedo_tint.z << "\n";
        oss << "metallic_scale = " << node.metallic_scale << "\n";
        oss << "roughness_scale = " << node.roughness_scale << "\n";
        oss << "cast_shadows = " << (node.cast_shadows ? "true" : "false") << "\n";
    }
    if (node.type == NodeType::CharacterBody3D) {
        if (node.asset_path[0] != '\0') {
            oss << "asset_path = \"" << escape_quoted(node.asset_path) << "\"\n";
        }
        const CharacterSettings& ch = node.character;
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
        oss << "albedo_tint = " << node.albedo_tint.x << ", " << node.albedo_tint.y << ", "
            << node.albedo_tint.z << "\n";
        oss << "cast_shadows = " << (node.cast_shadows ? "true" : "false") << "\n";
    }
    if (node.type == NodeType::MeshInstance || node.type == NodeType::CharacterBody3D) {
        const AnimationSettings& anim = node.animation;
        oss << "anim_clip = " << anim.clip_index << "\n";
        oss << "anim_speed = " << anim.playback_speed << "\n";
        oss << "anim_crossfade = " << anim.crossfade_duration << "\n";
        oss << "anim_looping = " << (anim.looping ? "true" : "false") << "\n";
        oss << "anim_playing = " << (anim.playing ? "true" : "false") << "\n";
    }
    if (node.type == NodeType::AudioSource3D) {
        const AudioSourceSettings& au = node.audio;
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
    oss << "shadow_bias = " << sun.shadow_bias << "\n";
    oss << "csm_lambda = " << sun.csm_lambda << "\n";
    oss << "sky_turbidity = " << sun.sky_turbidity << "\n";
    oss << "atmosphere_density = " << sun.atmosphere_density << "\n";
    oss << "ibl_intensity = " << sun.ibl_intensity << "\n";
    oss << "debug_cascades = " << (sun.debug_cascades ? "true" : "false") << "\n\n";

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
    oss << "use_gpu_culling = " << (sw.use_gpu_culling ? "true" : "false") << "\n";
    oss << "lod1_distance = " << sw.lod1_distance << "\n";
    oss << "lod2_distance = " << sw.lod2_distance << "\n";
    oss << "sim_speed = " << sw.sim_speed << "\n";
    oss << "spawn_seed = " << sw.spawn_seed << "\n";

    std::vector<const SceneNode*> ordered;
    ordered.reserve(scene.node_count());
    collect_nodes_preorder(scene, scene.root_id(), ordered);

    for (const SceneNode* node : ordered) {
        write_node_block(oss, scene, *node);
    }

    return oss.str();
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

}  // namespace irige::scene
