#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include "core/arena.hpp"
#include "core/timer.hpp"
#include "editor/editor_app.hpp"
#include "editor/project_manager.hpp"
#include "irige/c_api.h"
#include "rhi/renderer.hpp"

namespace {

std::filesystem::path resolve_exe_dir(const char* argv0) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (argv0 && *argv0) {
        const fs::path p = fs::absolute(fs::path(argv0), ec);
        if (!ec && p.has_parent_path()) {
            return p.parent_path();
        }
    }
    return fs::current_path(ec);
}

std::filesystem::path resolve_project_root(const std::filesystem::path& exe_dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path cwd = fs::current_path(ec);
    if (fs::exists(cwd / "CMakeLists.txt", ec) && fs::exists(cwd / "shaders", ec)) {
        return cwd;
    }
    fs::path probe = exe_dir;
    for (int i = 0; i < 4; ++i) {
        if (fs::exists(probe / "CMakeLists.txt", ec) && fs::exists(probe / "shaders", ec)) {
            return probe;
        }
        if (!probe.has_parent_path() || probe == probe.root_path()) {
            break;
        }
        probe = probe.parent_path();
    }
    return cwd.empty() ? exe_dir : cwd;
}

std::string resolve_asset_path(
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& project_root,
    std::string_view relative_path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path rel(relative_path);
    if (fs::exists(rel, ec)) {
        return rel.string();
    }
    const fs::path exe_rel = exe_dir / rel;
    if (fs::exists(exe_rel, ec)) {
        return exe_rel.string();
    }
    const fs::path root_rel = project_root / rel;
    if (fs::exists(root_rel, ec)) {
        return root_rel.string();
    }
    return rel.string();
}

irige::rhi::QualityPreset parse_quality_arg(int argc, char** argv) {
    using irige::rhi::QualityPreset;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string_view(argv[i]) == "--quality") {
            const std::string_view val(argv[i + 1]);
            if (val == "low") return QualityPreset::Low;
            if (val == "medium") return QualityPreset::Medium;
            if (val == "high") return QualityPreset::High;
            if (val == "ultra") return QualityPreset::Ultra;
        }
    }
    return QualityPreset::Medium;
}

std::uint64_t parse_max_frames_arg(int argc, char** argv) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string_view(argv[i]) == "--max-frames") {
            char* end = nullptr;
            const unsigned long long val = std::strtoull(argv[i + 1], &end, 10);
            if (end != argv[i + 1] && *end == '\0') {
                return static_cast<std::uint64_t>(val);
            }
        }
    }
    return 0;
}

bool has_flag_arg(int argc, char** argv, std::string_view flag) {
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == flag) {
            return true;
        }
    }
    return false;
}

std::string parse_project_arg(int argc, char** argv) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string_view(argv[i]) == "--project") {
            return std::string(argv[i + 1]);
        }
    }
    return {};
}

}  // namespace

int main(int argc, char** argv) {
    const IrigeEngineProbe probe = irige_core_probe();
    std::cout << "[Core] " << probe.engine_name
              << " v" << probe.version.major << "." << probe.version.minor << "." << probe.version.patch
              << " (ABI v" << probe.version.abi_version << ", " << probe.core_backend
              << ", " << probe.pointer_width_bits << "-bit "
              << (probe.is_debug_build ? "Debug" : "Release") << ")\n";

    if (!glfwInit()) {
        std::cerr << "[Engine] Failed to initialize GLFW\n";
        return 1;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    GLFWwindow* window = glfwCreateWindow(1440, 860, "Irige Game Engine | Editor", nullptr, nullptr);
    if (!window) {
        std::cerr << "[Engine] Failed to create OpenGL 4.5 window\n";
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);  // VSync enabled for smooth frame pacing

    const std::filesystem::path exe_dir = resolve_exe_dir(argc > 0 ? argv[0] : nullptr);
    const std::filesystem::path project_root = resolve_project_root(exe_dir);

    auto renderer = irige::rhi::create_renderer(irige::rhi::BackendAPI::OpenGL45);
    if (!renderer) {
        glfwDestroyWindow(window);
        glfwTerminate();
        return 1;
    }

    irige::rhi::RendererInitDesc init_desc{};
    init_desc.backend = irige::rhi::BackendAPI::OpenGL45;
    init_desc.proc_loader = glfwGetProcAddress;
    init_desc.vert_shader_path = resolve_asset_path(exe_dir, project_root, "shaders/pbr_terrain.vert");
    init_desc.frag_shader_path = resolve_asset_path(exe_dir, project_root, "shaders/pbr_terrain.frag");

    if (!renderer->init(init_desc)) {
        glfwDestroyWindow(window);
        glfwTerminate();
        return 1;
    }

    // 16 MB pre-allocated per-frame scratch arena (zero heap allocations inside render loop)
    irige::core::LinearArena frame_arena(16u * 1024u * 1024u);
    irige::core::FrameTimer timer(1.0 / 60.0);

    const irige::rhi::QualityPreset quality = parse_quality_arg(argc, argv);
    const std::uint64_t max_frames = parse_max_frames_arg(argc, argv);
    const bool skip_project_manager = has_flag_arg(argc, argv, "--skip-project-manager") || (max_frames > 0);
    const std::string project_arg = parse_project_arg(argc, argv);

    std::optional<irige::editor::ProjectManifest> selected_project;
    if (!project_arg.empty()) {
        irige::editor::ProjectManifest loaded{};
        std::string proj_err;
        if (!irige::editor::ProjectManager::load_manifest(project_arg, loaded, proj_err)) {
            std::cerr << "[ProjectManager] " << proj_err << "\n";
            renderer.reset();
            glfwDestroyWindow(window);
            glfwTerminate();
            return 1;
        }
        irige::editor::ProjectManager::add_recent(
            irige::editor::ProjectManager::default_recent_file_path(), loaded);
        selected_project = std::move(loaded);
    } else if (skip_project_manager) {
        selected_project = irige::editor::ProjectManager::starter_project(project_root);
    } else {
        selected_project = irige::editor::run_startup_project_manager(
            window, renderer.get(), project_root, exe_dir);
        if (!selected_project.has_value()) {
            renderer.reset();
            glfwDestroyWindow(window);
            glfwTerminate();
            return 0;
        }
    }

    irige::editor::EditorApp editor;
    const irige::editor::ProjectManifest* proj_ptr =
        selected_project.has_value() ? &(*selected_project) : nullptr;
    if (!editor.init(window, renderer.get(), quality, exe_dir, project_root, true, proj_ptr)) {
        glfwDestroyWindow(window);
        glfwTerminate();
        return 1;
    }

    std::uint64_t frame_num = 0;
    while (!glfwWindowShouldClose(window)) {
        editor.tick_and_render(frame_arena, timer);
        ++frame_num;
        if (max_frames > 0 && frame_num >= max_frames) {
            glfwSetWindowShouldClose(window, GLFW_TRUE);
        }
    }

    editor.shutdown();
    renderer.reset();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
