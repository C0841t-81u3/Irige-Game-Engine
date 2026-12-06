#include "editor/project_manager.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <utility>

#include "scene/camera.hpp"
#include "scene/scene.hpp"
#include "scene/scene_serializer.hpp"
#include "world/terrain.hpp"

namespace irige::editor {

namespace {

constexpr std::size_t kMaxRecentProjects = 10;

std::string_view trim_sv(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

std::string get_env_str(const char* name) {
#if defined(_WIN32)
    char* raw = nullptr;
    std::size_t len = 0;
    if (_dupenv_s(&raw, &len, name) == 0 && raw) {
        std::string res(raw);
        std::free(raw);
        return res;
    }
    return {};
#else
    const char* raw = std::getenv(name);
    return raw ? std::string(raw) : std::string{};
#endif
}

}  // namespace

std::filesystem::path ProjectManager::default_recent_file_path() {
    namespace fs = std::filesystem;
#if defined(_WIN32)
    const std::string appdata = get_env_str("APPDATA");
    if (!appdata.empty()) {
        return fs::path(appdata) / "Irige" / "recent_projects.txt";
    }
    const std::string profile = get_env_str("USERPROFILE");
    if (!profile.empty()) {
        return fs::path(profile) / ".irige" / "recent_projects.txt";
    }
#else
    const std::string xdg = get_env_str("XDG_CONFIG_HOME");
    if (!xdg.empty()) {
        return fs::path(xdg) / "irige" / "recent_projects.txt";
    }
    const std::string home = get_env_str("HOME");
    if (!home.empty()) {
        return fs::path(home) / ".config" / "irige" / "recent_projects.txt";
    }
#endif
    std::error_code ec;
    return fs::temp_directory_path(ec) / "irige_recent_projects.txt";
}

ProjectManifest ProjectManager::starter_project(const std::filesystem::path& engine_root) {
    return scene::starter_project_manifest(engine_root);
}

bool ProjectManager::save_manifest(
    const std::filesystem::path& project_dir,
    const ProjectManifest& manifest,
    std::string& out_error) {
    return scene::save_project_manifest(project_dir, manifest, out_error);
}

bool ProjectManager::load_manifest(
    const std::filesystem::path& path_or_dir,
    ProjectManifest& out_manifest,
    std::string& out_error) {
    return scene::load_project_manifest(path_or_dir, out_manifest, out_error);
}

bool ProjectManager::create_project(
    const std::filesystem::path& project_dir,
    std::string_view project_name,
    const std::filesystem::path& template_assets_dir,
    ProjectManifest& out_manifest,
    std::string& out_error) {
    out_error.clear();
    namespace fs = std::filesystem;

    const std::string_view clean_name = trim_sv(project_name);
    if (project_dir.empty() || clean_name.empty()) {
        out_error = "Project name and directory must not be empty";
        return false;
    }

    std::error_code ec;
    fs::create_directories(project_dir / "scenes", ec);
    if (ec) {
        out_error = "Failed to create project directory: " + ec.message();
        return false;
    }
    fs::create_directories(project_dir / "assets" / "models", ec);
    fs::create_directories(project_dir / "assets" / "audio", ec);
    fs::create_directories(project_dir / "scripts", ec);

    // Copy sample glTF and audio assets when available so new projects are immediately runnable
    for (const char* model_file : {"sample_pillar.glb", "sample_character.glb"}) {
        const fs::path src_model = template_assets_dir / "models" / model_file;
        const fs::path dst_model = project_dir / "assets" / "models" / model_file;
        if (fs::exists(src_model, ec)) {
            fs::copy_file(src_model, dst_model, fs::copy_options::overwrite_existing, ec);
        }
    }
    for (const char* audio_file : {"ambient_pad.wav", "beacon_chime.wav"}) {
        const fs::path src_audio = template_assets_dir / "audio" / audio_file;
        const fs::path dst_audio = project_dir / "assets" / "audio" / audio_file;
        if (fs::exists(src_audio, ec)) {
            fs::copy_file(src_audio, dst_audio, fs::copy_options::overwrite_existing, ec);
        }
    }

    scene::Scene starter_scene;
    starter_scene.reset_default(rhi::QualityPreset::Medium);
    {
        const auto& ts = starter_scene.terrain();
        world::HighlandConfig cfg = world::make_highland_config(ts.quality, ts.seed);
        cfg.world_size = ts.world_size;
        cfg.max_height = ts.max_height;
        cfg.octaves = ts.octaves;
        if (scene::SceneNode* pillar = starter_scene.find_node(starter_scene.sample_pillar_node_id())) {
            pillar->transform.position.y = world::sample_highland_height(
                pillar->transform.position.x, pillar->transform.position.z, cfg);
        }
        if (scene::SceneNode* player = starter_scene.find_node(starter_scene.player_node_id())) {
            player->transform.position.y = world::sample_highland_height(
                player->transform.position.x, player->transform.position.z, cfg);
            player->character_state.position[0] = player->transform.position.x;
            player->character_state.position[1] = player->transform.position.y;
            player->character_state.position[2] = player->transform.position.z;
            player->character_state.is_grounded = 1u;
        }
        if (scene::SceneNode* beacon = starter_scene.find_node(starter_scene.beacon_audio_node_id())) {
            beacon->transform.position.y = world::sample_highland_height(
                beacon->transform.position.x, beacon->transform.position.z, cfg) + 2.5f;
        }
    }
    scene::Camera starter_cam;
    starter_scene.sync_to_camera(starter_cam);

    const fs::path main_scene_path = project_dir / "scenes" / "main.irige";
    if (!scene::SceneSerializer::save(main_scene_path, starter_scene, starter_cam, out_error)) {
        return false;
    }

    ProjectManifest manifest{};
    manifest.name.assign(clean_name);
    manifest.version = "0.1.0";
    manifest.main_scene = "scenes/main.irige";
    manifest.assets_dir = "assets";
    manifest.root_dir = fs::weakly_canonical(project_dir, ec);
    if (ec || manifest.root_dir.empty()) {
        manifest.root_dir = project_dir.lexically_normal();
    }

    if (!save_manifest(project_dir, manifest, out_error)) {
        return false;
    }

    out_manifest = std::move(manifest);
    return true;
}

std::vector<RecentProjectEntry> ProjectManager::load_recent(const std::filesystem::path& history_file) {
    std::vector<RecentProjectEntry> result;
    std::ifstream ifs(history_file, std::ios::binary);
    if (!ifs.is_open()) {
        return result;
    }
    std::string line;
    while (std::getline(ifs, line) && result.size() < kMaxRecentProjects) {
        const std::size_t sep = line.find('|');
        if (sep == std::string::npos) {
            continue;
        }
        RecentProjectEntry entry;
        entry.name = std::string(trim_sv(std::string_view(line).substr(0, sep)));
        entry.path = std::string(trim_sv(std::string_view(line).substr(sep + 1)));
        if (!entry.name.empty() && !entry.path.empty()) {
            result.push_back(std::move(entry));
        }
    }
    return result;
}

void ProjectManager::save_recent(
    const std::filesystem::path& history_file,
    const std::vector<RecentProjectEntry>& entries) {
    if (history_file.empty()) {
        return;
    }
    std::error_code ec;
    if (history_file.has_parent_path()) {
        std::filesystem::create_directories(history_file.parent_path(), ec);
    }
    std::ofstream ofs(history_file, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        return;
    }
    const std::size_t count = std::min(entries.size(), kMaxRecentProjects);
    for (std::size_t i = 0; i < count; ++i) {
        ofs << entries[i].name << "|" << entries[i].path << "\n";
    }
}

void ProjectManager::add_recent(const std::filesystem::path& history_file, const ProjectManifest& manifest) {
    if (history_file.empty() || manifest.root_dir.empty()) {
        return;
    }
    std::vector<RecentProjectEntry> list = load_recent(history_file);
    const std::string normalized_dir = manifest.root_dir.lexically_normal().string();

    list.erase(
        std::remove_if(list.begin(), list.end(), [&](const RecentProjectEntry& e) {
            return std::filesystem::path(e.path).lexically_normal().string() == normalized_dir;
        }),
        list.end());

    list.insert(list.begin(), RecentProjectEntry{manifest.name, normalized_dir});
    if (list.size() > kMaxRecentProjects) {
        list.resize(kMaxRecentProjects);
    }
    save_recent(history_file, list);
}

}  // namespace irige::editor
