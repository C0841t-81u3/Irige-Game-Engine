#pragma once

#include <cstdint>
#include <filesystem>
#include <string_view>
#include <vector>

#include "editor/panels/editor_panel.hpp"

namespace irige::editor {

struct CachedAssetEntry {
    char name[128]{};
    char full_path[1024]{};
    std::uint64_t size_bytes{0};
    bool is_directory{false};
    bool is_script_library{false};
    bool is_model_asset{false};
    bool is_scene_file{false};
    bool is_audio_file{false};
};

enum class BottomTab : int {
    None = -1,
    AssetBrowser = 0,
    OutputConsole = 1,
    Profiler = 2,
};

/// Tabbed bottom workspace panel combining the cached Asset Browser, Console Log,
/// and live zero-allocation Frame Profiler breakdown.
class AssetConsolePanel final : public IEditorPanel {
public:
    void configure_paths(
        const std::filesystem::path& project_root,
        const std::filesystem::path& exe_dir,
        const std::filesystem::path& engine_root);

    void set_project_root(const std::filesystem::path& project_root);
    void refresh_assets();
    void select_tab(BottomTab tab) noexcept { requested_tab_ = static_cast<int>(tab); }

    void draw(EditorContext& ctx) override;

private:
    void draw_asset_browser_tab(EditorContext& ctx);
    void draw_output_console_tab(EditorContext& ctx);
    void draw_profiler_tab(EditorContext& ctx);
    void spawn_or_assign_model(EditorContext& ctx, std::string_view raw_path);
    void spawn_or_assign_audio(EditorContext& ctx, std::string_view raw_path);

    std::filesystem::path project_root_{};
    std::filesystem::path exe_dir_{};
    std::filesystem::path engine_root_{};
    std::filesystem::path browser_dir_{};

    char browser_dir_display_[1024]{};
    std::vector<CachedAssetEntry> browser_entries_{};
    int selected_browser_index_{-1};

    bool show_info_{true};
    bool show_warn_{true};
    bool show_error_{true};
    bool console_auto_scroll_{true};
    std::uint64_t last_console_seq_{0};
    int requested_tab_{-1};
};

}  // namespace irige::editor
