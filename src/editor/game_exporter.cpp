#include "editor/game_exporter.hpp"

#include <algorithm>
#include <memory>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "scene/scene_serializer.hpp"
#include "scripting/native_script_host.hpp"

namespace irige::editor {

namespace {

constexpr const char* runtime_executable_name() noexcept {
#if defined(_WIN32)
    return "irige_runtime.exe";
#else
    return "irige_runtime";
#endif
}

struct CopyTracker {
    std::unordered_set<std::string> copied_dsts{};
    std::size_t file_count{0};
    std::uint64_t byte_count{0};

    bool copy_file(
        const std::filesystem::path& src,
        const std::filesystem::path& dst,
        bool make_executable,
        std::string& out_error) {
        namespace fs = std::filesystem;
        std::error_code ec;
        if (!fs::exists(src, ec) || !fs::is_regular_file(src, ec)) {
            out_error = "Missing source file: " + src.string();
            return false;
        }
        if (fs::exists(dst, ec) && fs::equivalent(src, dst, ec)) {
            return true;
        }
        const std::string key = dst.lexically_normal().string();
        if (!copied_dsts.insert(key).second) {
            return true;
        }
        if (dst.has_parent_path()) {
            fs::create_directories(dst.parent_path(), ec);
            if (ec) {
                out_error = "Failed creating directory '" + dst.parent_path().string() + "': " + ec.message();
                return false;
            }
        }
        if (!fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec) || ec) {
            out_error = "Failed copying '" + src.string() + "' -> '" + dst.string() + "': " + ec.message();
            return false;
        }
        if (make_executable) {
            const fs::perms src_perms = fs::status(src, ec).permissions();
            const fs::perms exec_perms =
                fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec;
            fs::permissions(dst, src_perms | exec_perms, fs::perm_options::replace, ec);
        }
        const std::uint64_t sz = fs::file_size(dst, ec);
        if (!ec) {
            byte_count += sz;
        }
        ++file_count;
        return true;
    }

    bool copy_directory(
        const std::filesystem::path& src_dir,
        const std::filesystem::path& dst_dir,
        std::string& out_error) {
        namespace fs = std::filesystem;
        std::error_code ec;
        if (!fs::exists(src_dir, ec) || !fs::is_directory(src_dir, ec)) {
            return true;
        }
        if (fs::exists(dst_dir, ec) && fs::equivalent(src_dir, dst_dir, ec)) {
            return true;
        }
        fs::create_directories(dst_dir, ec);
        if (ec) {
            out_error = "Failed creating directory '" + dst_dir.string() + "': " + ec.message();
            return false;
        }

        for (fs::recursive_directory_iterator it(
                 src_dir, fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::recursive_directory_iterator();
             it.increment(ec)) {
            const fs::path rel = fs::relative(it->path(), src_dir, ec);
            if (ec || rel.empty()) {
                continue;
            }
            const fs::path target = dst_dir / rel;
            if (it->is_directory(ec)) {
                fs::create_directories(target, ec);
            } else if (it->is_regular_file(ec)) {
                if (!copy_file(it->path(), target, false, out_error)) {
                    return false;
                }
            }
        }
        return true;
    }
};

void collect_scene_scripts(
    const scene::Scene& scene,
    std::vector<std::string>& out_scripts) {
    for (const auto& node : scene.nodes()) {
        if (node.script_path[0] == '\0') {
            continue;
        }
        const std::string sp(node.script_path);
        if (std::find(out_scripts.begin(), out_scripts.end(), sp) == out_scripts.end()) {
            out_scripts.push_back(sp);
        }
    }
}

bool resolve_script_binary_any(
    std::string_view raw_path,
    const std::filesystem::path& project_root,
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& engine_root,
    std::filesystem::path& out_binary) {
    const std::filesystem::path candidates[] = {
        project_root,
        exe_dir,
        engine_root,
        engine_root / "build",
        engine_root / "build-debug",
    };
    for (const auto& base : candidates) {
        if (!base.empty() && scripting::NativeScriptHost::resolve_library_path(raw_path, base, out_binary)) {
            return true;
        }
    }
    return false;
}

}  // namespace

std::filesystem::path GameExporter::find_runtime_binary(
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& engine_root) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const char* bin_name = runtime_executable_name();

    const fs::path candidates[] = {
        exe_dir / bin_name,
        engine_root / "build" / bin_name,
        engine_root / "build-debug" / bin_name,
        fs::current_path(ec) / bin_name,
    };
    for (const auto& cand : candidates) {
        if (!cand.empty() && fs::exists(cand, ec) && fs::is_regular_file(cand, ec)) {
            return cand;
        }
    }
    return {};
}

ExportResult GameExporter::export_project(const ExportRequest& request) {
    namespace fs = std::filesystem;
    ExportResult res{};

    if (request.output_dir.empty()) {
        res.error_message = "Export output directory must not be empty";
        return res;
    }

    const fs::path runtime_src = find_runtime_binary(request.exe_dir, request.engine_root);
    if (runtime_src.empty()) {
        res.error_message =
            std::string("Could not locate standalone runtime binary '") +
            runtime_executable_name() + "'. Build irige_runtime first.";
        return res;
    }

    std::error_code ec;
    const fs::path out_dir = request.output_dir.lexically_normal();
    fs::create_directories(out_dir, ec);
    if (ec) {
        res.error_message = "Failed to create export directory: " + ec.message();
        return res;
    }

    CopyTracker tracker;

    // 1. Copy standalone runtime executable
    const fs::path runtime_dst = out_dir / runtime_executable_name();
    if (!tracker.copy_file(runtime_src, runtime_dst, true, res.error_message)) {
        return res;
    }
    res.runtime_binary = runtime_dst;

    // 2. Write project.irige manifest
    scene::ProjectManifest exported_manifest = request.project;
    if (exported_manifest.name.empty()) {
        exported_manifest.name = "Irige Game";
    }
    if (exported_manifest.main_scene.empty()) {
        exported_manifest.main_scene = "assets/scenes/default.irige";
    }
    if (exported_manifest.assets_dir.empty()) {
        exported_manifest.assets_dir = "assets";
    }
    if (!scene::save_project_manifest(out_dir, exported_manifest, res.error_message)) {
        return res;
    }
    const fs::path out_manifest = out_dir / "project.irige";
    const std::uint64_t manifest_sz = fs::file_size(out_manifest, ec);
    if (!ec) {
        tracker.byte_count += manifest_sz;
    }
    ++tracker.file_count;

    // 3. Copy shaders/
    fs::path shaders_src = request.exe_dir / "shaders";
    if (!fs::exists(shaders_src, ec) || !fs::is_directory(shaders_src, ec)) {
        shaders_src = request.engine_root / "shaders";
    }
    if (!fs::exists(shaders_src, ec) || !fs::is_directory(shaders_src, ec)) {
        res.error_message = "Missing shaders directory for export";
        return res;
    }
    if (!tracker.copy_directory(shaders_src, out_dir / "shaders", res.error_message)) {
        return res;
    }

    // 4. Copy project assets/ and scenes/
    const fs::path project_root = request.project.root_dir.empty()
        ? request.engine_root
        : request.project.root_dir;

    const fs::path proj_assets = project_root / exported_manifest.assets_dir;
    const fs::path out_assets = out_dir / exported_manifest.assets_dir;
    if (fs::exists(proj_assets, ec) && fs::is_directory(proj_assets, ec)) {
        if (!tracker.copy_directory(proj_assets, out_assets, res.error_message)) {
            return res;
        }
    } else if (!request.engine_root.empty()) {
        const fs::path eng_assets = request.engine_root / "assets";
        if (fs::exists(eng_assets, ec) && !tracker.copy_directory(eng_assets, out_assets, res.error_message)) {
            return res;
        }
    }

    const fs::path proj_scenes = project_root / "scenes";
    if (fs::exists(proj_scenes, ec) && fs::is_directory(proj_scenes, ec)) {
        if (!tracker.copy_directory(proj_scenes, out_dir / "scenes", res.error_message)) {
            return res;
        }
    }

    // Ensure explicit main_scene is present inside out_dir even if stored outside assets/ or scenes/
    const fs::path main_rel(exported_manifest.main_scene);
    if (main_rel.is_relative()) {
        const fs::path dst_main = out_dir / main_rel;
        if (!fs::exists(dst_main, ec)) {
            fs::path src_main = project_root / main_rel;
            if (!fs::exists(src_main, ec)) {
                src_main = request.engine_root / main_rel;
            }
            if (fs::exists(src_main, ec) && !tracker.copy_file(src_main, dst_main, false, res.error_message)) {
                return res;
            }
        }
    }

    // 5. Discover & copy compiled native script libraries referenced by project scenes
    std::vector<std::string> script_refs;
    if (request.active_scene) {
        collect_scene_scripts(*request.active_scene, script_refs);
    }

    auto scratch_scene = std::make_unique<scene::Scene>();
    scene::Camera scratch_cam;
    std::string scene_err;
    for (fs::recursive_directory_iterator it(
             out_dir, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator();
         it.increment(ec)) {
        if (!it->is_regular_file(ec)) {
            continue;
        }
        const fs::path& p = it->path();
        if (p.extension() == ".irige" && p.filename() != "project.irige") {
            if (scene::SceneSerializer::load(p, *scratch_scene, scratch_cam, scene_err)) {
                collect_scene_scripts(*scratch_scene, script_refs);
            }
        }
    }

    for (const std::string& raw_script : script_refs) {
        fs::path bin_src;
        if (!resolve_script_binary_any(
                raw_script, project_root, request.exe_dir, request.engine_root, bin_src)) {
            continue;
        }
        const fs::path raw_p(raw_script);
        fs::path dst_rel = (!raw_p.is_absolute() && raw_p.has_parent_path())
            ? (raw_p.parent_path() / bin_src.filename())
            : (fs::path("scripts") / bin_src.filename());
        if (!tracker.copy_file(bin_src, out_dir / dst_rel, true, res.error_message)) {
            return res;
        }
    }

    res.success = true;
    res.files_copied = tracker.file_count;
    res.total_bytes = tracker.byte_count;
    return res;
}

}  // namespace irige::editor
