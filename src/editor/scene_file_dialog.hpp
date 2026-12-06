#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace irige::editor {

struct SceneDialogResult {
    bool load_requested{false};
    bool save_requested{false};
    std::string path{};
};

/// Encapsulates the Open / Save `.irige` scene modal dialogs and scene file discovery.
class SceneFileDialog {
public:
    void open_load(
        const std::filesystem::path& current_scene,
        const std::filesystem::path& project_root,
        const std::filesystem::path& engine_root);

    void open_save_as(
        const std::filesystem::path& current_scene,
        const std::filesystem::path& project_root);

    void set_error(const char* msg) noexcept;

    [[nodiscard]] SceneDialogResult draw();

private:
    void refresh_files(
        const std::filesystem::path& project_root,
        const std::filesystem::path& engine_root);

    bool request_open_{false};
    bool request_save_{false};
    char path_buf_[512]{"scenes/untitled.irige"};
    char error_buf_[256]{};
    std::vector<std::string> discovered_files_{};
};

}  // namespace irige::editor
