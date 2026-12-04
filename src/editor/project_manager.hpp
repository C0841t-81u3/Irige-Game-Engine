#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct GLFWwindow;

namespace irige::rhi {
class IRenderer;
}

namespace irige::editor {

struct ProjectManifest {
    static constexpr int kFormatVersion = 1;

    std::string name{"Irige Starter Project"};
    std::string version{"0.1.0"};
    std::string main_scene{"assets/scenes/default.irige"};
    std::string assets_dir{"assets"};
    std::filesystem::path root_dir{};
};

struct RecentProjectEntry {
    std::string name;
    std::string path;
};

struct ProjectSelection {
    bool confirmed{false};
    bool cancelled{false};
    ProjectManifest manifest{};
};

/// Godot-inspired Project Manager: handles `project.irige` manifests, project scaffolding,
/// recent-project persistence, and the dark-slate startup / switcher ImGui screen.
class ProjectManager {
public:
    ProjectManager() = default;

    void configure(
        const std::filesystem::path& engine_root,
        const std::filesystem::path& exe_dir,
        const std::filesystem::path& history_file = default_recent_file_path());

    void refresh_recent();

    /// Renders the full-viewport Project Manager UI (zero per-frame heap allocations while idle).
    ProjectSelection draw_ui(bool allow_cancel = false);

    [[nodiscard]] static std::filesystem::path default_recent_file_path();
    [[nodiscard]] static ProjectManifest starter_project(const std::filesystem::path& engine_root);

    static bool save_manifest(
        const std::filesystem::path& project_dir,
        const ProjectManifest& manifest,
        std::string& out_error);

    static bool load_manifest(
        const std::filesystem::path& path_or_dir,
        ProjectManifest& out_manifest,
        std::string& out_error);

    static bool create_project(
        const std::filesystem::path& project_dir,
        std::string_view project_name,
        const std::filesystem::path& template_assets_dir,
        ProjectManifest& out_manifest,
        std::string& out_error);

    [[nodiscard]] static std::vector<RecentProjectEntry> load_recent(const std::filesystem::path& history_file);
    static void save_recent(const std::filesystem::path& history_file, const std::vector<RecentProjectEntry>& entries);
    static void add_recent(const std::filesystem::path& history_file, const ProjectManifest& manifest);

private:
    void set_error(std::string_view msg) noexcept;

    std::filesystem::path engine_root_{};
    std::filesystem::path exe_dir_{};
    std::filesystem::path history_file_{};

    std::vector<RecentProjectEntry> recent_entries_{};
    int selected_recent_idx_{-1};

    char new_name_buf_[128]{"NewIrigeGame"};
    char new_dir_buf_[512]{};
    char open_dir_buf_[512]{};
    char error_buf_[512]{};
};

/// Shows the modal startup Project Manager screen before launching the full 3D editor.
/// Returns `std::nullopt` if the user closes the window before choosing a project.
[[nodiscard]] std::optional<ProjectManifest> run_startup_project_manager(
    GLFWwindow* window,
    rhi::IRenderer* renderer,
    const std::filesystem::path& engine_root,
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& history_file = ProjectManager::default_recent_file_path());

}  // namespace irige::editor
