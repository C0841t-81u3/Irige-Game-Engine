#include "editor/scene_file_dialog.hpp"

#include <algorithm>
#include <cstring>
#include <string_view>
#include <imgui.h>

#include "editor/theme.hpp"

namespace irige::editor {

namespace {

void copy_str(char* dst, std::size_t cap, std::string_view src) noexcept {
    if (cap == 0) {
        return;
    }
    const std::size_t n = std::min(src.size(), cap - 1u);
    if (n > 0) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

bool is_scene_file_ext(const std::filesystem::path& p) {
    return p.extension().string() == ".irige" && p.filename() != "project.irige";
}

}  // namespace

void SceneFileDialog::set_error(const char* msg) noexcept {
    copy_str(error_buf_, sizeof(error_buf_), msg ? msg : "");
}

void SceneFileDialog::refresh_files(
    const std::filesystem::path& project_root,
    const std::filesystem::path& engine_root) {
    discovered_files_.clear();
    namespace fs = std::filesystem;
    std::error_code ec;

    auto scan_dir = [&](const fs::path& dir) {
        if (dir.empty() || !fs::exists(dir, ec) || !fs::is_directory(dir, ec)) {
            return;
        }
        for (const auto& entry : fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec)) {
            if (entry.is_regular_file(ec) && is_scene_file_ext(entry.path())) {
                discovered_files_.push_back(entry.path().lexically_normal().string());
            }
        }
    };

    scan_dir(project_root / "scenes");
    scan_dir(project_root / "assets" / "scenes");
    if (engine_root != project_root) {
        scan_dir(engine_root / "assets" / "scenes");
    }
    std::sort(discovered_files_.begin(), discovered_files_.end());
    discovered_files_.erase(
        std::unique(discovered_files_.begin(), discovered_files_.end()),
        discovered_files_.end());
}

void SceneFileDialog::open_load(
    const std::filesystem::path& current_scene,
    const std::filesystem::path& project_root,
    const std::filesystem::path& engine_root) {
    refresh_files(project_root, engine_root);
    error_buf_[0] = '\0';
    if (!current_scene.empty()) {
        copy_str(path_buf_, sizeof(path_buf_), current_scene.string());
    } else if (!discovered_files_.empty()) {
        copy_str(path_buf_, sizeof(path_buf_), discovered_files_[0]);
    } else {
        copy_str(path_buf_, sizeof(path_buf_), (project_root / "scenes" / "main.irige").string());
    }
    request_open_ = true;
}

void SceneFileDialog::open_save_as(
    const std::filesystem::path& current_scene,
    const std::filesystem::path& project_root) {
    error_buf_[0] = '\0';
    copy_str(path_buf_, sizeof(path_buf_),
             !current_scene.empty()
                 ? current_scene.string()
                 : (project_root / "scenes" / "main.irige").string());
    request_save_ = true;
}

SceneDialogResult SceneFileDialog::draw() {
    SceneDialogResult res{};
    if (request_open_) {
        ImGui::OpenPopup("Open Scene");
        request_open_ = false;
    }
    if (request_save_) {
        ImGui::OpenPopup("Save Scene As");
        request_save_ = false;
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(540.0f, 320.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Open Scene", nullptr, ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextColored(theme::kAccentBlueHover, "Discovered .irige Scenes");
        ImGui::BeginChild("##OpenSceneList", ImVec2(0.0f, 160.0f), ImGuiChildFlags_Borders);
        if (discovered_files_.empty()) {
            ImGui::TextColored(theme::kTextMuted, "No .irige scenes found under scenes/ or assets/scenes/.");
        }
        for (const auto& file : discovered_files_) {
            const bool selected = (std::string_view(path_buf_) == file);
            if (ImGui::Selectable(file.c_str(), selected, ImGuiSelectableFlags_AllowDoubleClick)) {
                copy_str(path_buf_, sizeof(path_buf_), file);
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    res.load_requested = true;
                    res.path = path_buf_;
                }
            }
        }
        ImGui::EndChild();

        ImGui::Spacing();
        ImGui::InputText("Path", path_buf_, sizeof(path_buf_));
        if (error_buf_[0] != '\0') {
            ImGui::TextColored(theme::kErrorRed, "%s", error_buf_);
        }
        if (ImGui::Button("Load Scene", ImVec2(120.0f, 0.0f))) {
            res.load_requested = true;
            res.path = path_buf_;
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(100.0f, 0.0f))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(500.0f, 150.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Save Scene As", nullptr, ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::InputText("Save Path", path_buf_, sizeof(path_buf_));
        if (error_buf_[0] != '\0') {
            ImGui::TextColored(theme::kErrorRed, "%s", error_buf_);
        }
        ImGui::Spacing();
        if (ImGui::Button("Save Scene", ImVec2(120.0f, 0.0f))) {
            res.save_requested = true;
            res.path = path_buf_;
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(100.0f, 0.0f))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    return res;
}

}  // namespace irige::editor
