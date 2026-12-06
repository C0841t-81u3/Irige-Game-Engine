#include "scene/project_manifest.hpp"

#include <fstream>
#include <string_view>
#include <utility>

namespace irige::scene {

namespace {

std::string_view trim_sv(std::string_view sv) noexcept {
    while (!sv.empty() &&
           (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() &&
           (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

std::string unquote_value(std::string_view val) {
    val = trim_sv(val);
    if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
        val.remove_prefix(1);
        val.remove_suffix(1);
    }
    return std::string(val);
}

}  // namespace

ProjectManifest starter_project_manifest(const std::filesystem::path& engine_root) {
    ProjectManifest m{};
    m.name = "Irige Starter Project";
    m.version = "0.1.0";
    m.main_scene = "assets/scenes/default.irige";
    m.assets_dir = "assets";
    std::error_code ec;
    m.root_dir = std::filesystem::weakly_canonical(engine_root, ec);
    if (ec || m.root_dir.empty()) {
        m.root_dir = engine_root.lexically_normal();
    }
    return m;
}

bool save_project_manifest(
    const std::filesystem::path& project_dir,
    const ProjectManifest& manifest,
    std::string& out_error) {
    out_error.clear();
    if (project_dir.empty()) {
        out_error = "Project directory is empty";
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(project_dir, ec);
    if (ec) {
        out_error = "Failed to create project directory: " + ec.message();
        return false;
    }
    const std::filesystem::path manifest_path = project_dir / "project.irige";
    std::ofstream ofs(manifest_path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        out_error = "Failed to open manifest for writing: " + manifest_path.string();
        return false;
    }

    ofs << "[irige_project format=" << ProjectManifest::kFormatVersion << "]\n"
        << "name = " << manifest.name << "\n"
        << "version = " << manifest.version << "\n"
        << "main_scene = " << manifest.main_scene << "\n"
        << "assets_dir = " << manifest.assets_dir << "\n";
    ofs.flush();
    if (!ofs.good()) {
        out_error = "Failed writing manifest: " + manifest_path.string();
        return false;
    }
    return true;
}

bool load_project_manifest(
    const std::filesystem::path& path_or_dir,
    ProjectManifest& out_manifest,
    std::string& out_error) {
    out_error.clear();
    namespace fs = std::filesystem;
    std::error_code ec;

    fs::path manifest_path = path_or_dir;
    fs::path project_dir = path_or_dir;
    if (fs::is_directory(path_or_dir, ec)) {
        manifest_path = path_or_dir / "project.irige";
    } else if (path_or_dir.filename() == "project.irige") {
        project_dir = path_or_dir.parent_path();
    }

    if (!fs::exists(manifest_path, ec) || !fs::is_regular_file(manifest_path, ec)) {
        out_error = "Manifest not found: " + manifest_path.string();
        return false;
    }

    std::ifstream ifs(manifest_path, std::ios::binary);
    if (!ifs.is_open()) {
        out_error = "Failed to open project manifest: " + manifest_path.string();
        return false;
    }

    ProjectManifest parsed{};
    parsed.root_dir = fs::weakly_canonical(project_dir, ec);
    if (ec || parsed.root_dir.empty()) {
        parsed.root_dir = project_dir.lexically_normal();
    }

    bool saw_header = false;
    std::string line;
    while (std::getline(ifs, line)) {
        const std::string_view sv = trim_sv(line);
        if (sv.empty() || sv[0] == '#' || sv[0] == ';') {
            continue;
        }
        if (sv.front() == '[' && sv.back() == ']') {
            if (sv.rfind("[irige_project", 0) == 0) {
                saw_header = true;
            }
            continue;
        }
        if (!saw_header) {
            out_error = "Invalid project.irige header";
            return false;
        }
        const std::size_t eq = sv.find('=');
        if (eq == std::string_view::npos) {
            continue;
        }
        const std::string_view key = trim_sv(sv.substr(0, eq));
        const std::string val = unquote_value(sv.substr(eq + 1));
        if (key == "name" && !val.empty()) {
            parsed.name = val;
        } else if (key == "version" && !val.empty()) {
            parsed.version = val;
        } else if (key == "main_scene" && !val.empty()) {
            parsed.main_scene = val;
        } else if (key == "assets_dir" && !val.empty()) {
            parsed.assets_dir = val;
        }
    }

    if (!saw_header) {
        out_error = "Missing [irige_project] header in " + manifest_path.string();
        return false;
    }

    out_manifest = std::move(parsed);
    return true;
}

}  // namespace irige::scene
