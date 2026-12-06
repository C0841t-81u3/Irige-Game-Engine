#include "editor/panels/asset_console_panel.hpp"

#include <algorithm>
#include <cstring>
#include <imgui.h>

namespace irige::editor {

namespace {

void copy_cstr(char* dst, std::size_t cap, std::string_view src) noexcept {
    if (cap == 0) {
        return;
    }
    const std::size_t n = std::min(src.size(), cap - 1u);
    if (n > 0) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

bool is_shared_library_ext(const std::filesystem::path& p) {
    const std::string ext = p.extension().string();
    return ext == ".so" || ext == ".dll" || ext == ".dylib";
}

bool is_model_file_ext(const std::filesystem::path& p) {
    const std::string ext = p.extension().string();
    return ext == ".glb" || ext == ".gltf";
}

bool is_scene_file_ext(const std::filesystem::path& p) {
    return p.extension().string() == ".irige" && p.filename() != "project.irige";
}

bool is_audio_file_ext(const std::filesystem::path& p) {
    const std::string ext = p.extension().string();
    return ext == ".wav" || ext == ".ogg" || ext == ".mp3";
}

}  // namespace

void AssetConsolePanel::configure_paths(
    const std::filesystem::path& project_root,
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& engine_root) {
    project_root_ = project_root;
    exe_dir_ = exe_dir;
    engine_root_ = engine_root;
    browser_dir_ = project_root_;
    refresh_assets();
}

void AssetConsolePanel::set_project_root(const std::filesystem::path& project_root) {
    project_root_ = project_root;
    browser_dir_ = project_root_;
    refresh_assets();
}

void AssetConsolePanel::refresh_assets() {
    browser_entries_.clear();
    selected_browser_index_ = -1;

    namespace fs = std::filesystem;
    std::error_code ec;
    browser_dir_ = browser_dir_.lexically_normal();
    if (!fs::exists(browser_dir_, ec) || !fs::is_directory(browser_dir_, ec)) {
        browser_dir_ = project_root_.lexically_normal();
    }
    copy_cstr(browser_dir_display_, sizeof(browser_dir_display_), browser_dir_.string());

    for (const auto& entry : fs::directory_iterator(browser_dir_, fs::directory_options::skip_permission_denied, ec)) {
        const fs::path& p = entry.path();
        const std::string fname = p.filename().string();
        if (fname.empty() || fname[0] == '.') {
            continue;
        }
        CachedAssetEntry item{};
        copy_cstr(item.name, sizeof(item.name), fname);
        copy_cstr(item.full_path, sizeof(item.full_path), p.string());
        item.is_directory = entry.is_directory(ec);
        item.is_script_library = !item.is_directory && is_shared_library_ext(p);
        item.is_model_asset = !item.is_directory && is_model_file_ext(p);
        item.is_scene_file = !item.is_directory && is_scene_file_ext(p);
        item.is_audio_file = !item.is_directory && is_audio_file_ext(p);
        if (!item.is_directory) {
            item.size_bytes = entry.file_size(ec);
        }
        browser_entries_.push_back(item);
    }

    std::sort(browser_entries_.begin(), browser_entries_.end(),
              [](const CachedAssetEntry& a, const CachedAssetEntry& b) {
                  if (a.is_directory != b.is_directory) {
                      return a.is_directory > b.is_directory;
                  }
                  return std::string_view(a.name) < std::string_view(b.name);
              });
}

void AssetConsolePanel::draw(EditorContext& ctx) {
    ImGui::Begin("Assets & Console");

    if (ImGui::BeginTabBar("##AssetConsoleTabs")) {
        const auto tab_flags = [&](BottomTab tab) -> ImGuiTabItemFlags {
            return (requested_tab_ == static_cast<int>(tab)) ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        };

        if (ImGui::BeginTabItem("Asset Browser", nullptr, tab_flags(BottomTab::AssetBrowser))) {
            draw_asset_browser_tab(ctx);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Output Console", nullptr, tab_flags(BottomTab::OutputConsole))) {
            draw_output_console_tab(ctx);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Profiler", nullptr, tab_flags(BottomTab::Profiler))) {
            draw_profiler_tab(ctx);
            ImGui::EndTabItem();
        }
        requested_tab_ = -1;
        ImGui::EndTabBar();
    }

    ImGui::End();
}

}  // namespace irige::editor
