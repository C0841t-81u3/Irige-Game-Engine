#include "editor/project_manager.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#include "editor/theme.hpp"
#include "rhi/renderer.hpp"

namespace irige::editor {

namespace {

void copy_cstr_buf(char* dst, std::size_t cap, std::string_view src) noexcept {
    if (cap == 0) {
        return;
    }
    const std::size_t n = std::min(src.size(), cap - 1);
    if (n > 0) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

}  // namespace

void ProjectManager::configure(
    const std::filesystem::path& engine_root,
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& history_file) {
    engine_root_ = engine_root;
    exe_dir_ = exe_dir;
    history_file_ = history_file;
    error_buf_[0] = '\0';

    std::error_code ec;
    const std::filesystem::path base_projects =
        std::filesystem::temp_directory_path(ec) / "irige_projects" / "MyIrigeProject";
    copy_cstr_buf(new_dir_buf_, sizeof(new_dir_buf_), base_projects.string());
    copy_cstr_buf(open_dir_buf_, sizeof(open_dir_buf_), engine_root.string());
    refresh_recent();
}

void ProjectManager::refresh_recent() {
    recent_entries_ = load_recent(history_file_);
    selected_recent_idx_ = recent_entries_.empty() ? -1 : 0;
}

void ProjectManager::set_error(std::string_view msg) noexcept {
    copy_cstr_buf(error_buf_, sizeof(error_buf_), msg);
}

ProjectSelection ProjectManager::draw_ui(bool allow_cancel) {
    ProjectSelection selection{};

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);

    constexpr ImGuiWindowFlags kPmFlags =
        ImGuiWindowFlags_NoDocking |
        ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(28.0f, 24.0f));
    ImGui::Begin("##IrigeProjectManager", nullptr, kPmFlags);
    ImGui::PopStyleVar();

    ImGui::TextColored(theme::kAccentBlueHover, "IRIGE GAME ENGINE");
    ImGui::SameLine();
    ImGui::TextColored(theme::kTextMuted, "  |  Project Manager  (v0.1.0)");
    if (allow_cancel) {
        ImGui::SameLine(ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - 96.0f);
        if (ImGui::Button("Back to Editor", ImVec2(96.0f, 0.0f))) {
            selection.cancelled = true;
        }
    }
    ImGui::Separator();
    ImGui::Spacing();

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.114f, 0.137f, 0.173f, 1.0f));
    ImGui::BeginChild("##StarterBanner", ImVec2(0.0f, 84.0f), ImGuiChildFlags_Borders);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Built-in Starter Project");
    ImGui::TextColored(
        theme::kTextMuted,
        "Highland Terrain + 10K Rust SoA ECS + Directional PCF Shadows + Sample glTF 2.0 Pillar (assets/scenes/default.irige)");
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, theme::kAccentBlueActive);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, theme::kAccentBlue);
    if (ImGui::Button("Open Starter Project", ImVec2(190.0f, 30.0f))) {
        selection.manifest = starter_project(engine_root_);
        add_recent(history_file_, selection.manifest);
        selection.confirmed = true;
    }
    ImGui::PopStyleColor(2);
    ImGui::EndChild();
    ImGui::PopStyleColor();

    ImGui::Spacing();

    const float total_w = ImGui::GetContentRegionAvail().x;
    const float left_w = total_w * 0.48f;
    const float panel_h = std::max(240.0f, ImGui::GetContentRegionAvail().y - 44.0f);

    ImGui::BeginChild("##RecentProjectsCol", ImVec2(left_w, panel_h), ImGuiChildFlags_Borders);
    ImGui::TextColored(theme::kAccentBlueHover, "Recent Projects");
    ImGui::SameLine();
    if (ImGui::SmallButton("Refresh")) {
        refresh_recent();
    }
    ImGui::Separator();

    const float list_h = std::max(120.0f, ImGui::GetContentRegionAvail().y - 38.0f);
    ImGui::BeginChild("##RecentListScroll", ImVec2(0.0f, list_h), ImGuiChildFlags_None);
    if (recent_entries_.empty()) {
        ImGui::TextColored(theme::kTextMuted, "No recent projects recorded yet.");
    }
    for (std::size_t i = 0; i < recent_entries_.size(); ++i) {
        const auto& e = recent_entries_[i];
        const bool is_sel = (static_cast<int>(i) == selected_recent_idx_);
        char row_buf[640];
        std::snprintf(row_buf, sizeof(row_buf), "%s\n  %s", e.name.c_str(), e.path.c_str());
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::Selectable(row_buf, is_sel, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0.0f, 38.0f))) {
            selected_recent_idx_ = static_cast<int>(i);
            copy_cstr_buf(open_dir_buf_, sizeof(open_dir_buf_), e.path);
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                ProjectManifest loaded{};
                std::string err;
                if (load_manifest(e.path, loaded, err)) {
                    add_recent(history_file_, loaded);
                    selection.manifest = std::move(loaded);
                    selection.confirmed = true;
                } else {
                    set_error(err);
                }
            }
        }
        ImGui::PopID();
    }
    ImGui::EndChild();

    const bool has_recent_sel =
        selected_recent_idx_ >= 0 &&
        static_cast<std::size_t>(selected_recent_idx_) < recent_entries_.size();
    ImGui::BeginDisabled(!has_recent_sel);
    if (ImGui::Button("Open Selected", ImVec2(140.0f, 0.0f))) {
        const auto& entry = recent_entries_[static_cast<std::size_t>(selected_recent_idx_)];
        ProjectManifest loaded{};
        std::string err;
        if (load_manifest(entry.path, loaded, err)) {
            add_recent(history_file_, loaded);
            selection.manifest = std::move(loaded);
            selection.confirmed = true;
        } else {
            set_error(err);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Remove")) {
        recent_entries_.erase(recent_entries_.begin() + selected_recent_idx_);
        save_recent(history_file_, recent_entries_);
        refresh_recent();
    }
    ImGui::EndDisabled();
    ImGui::EndChild();

    ImGui::SameLine(0.0f, 16.0f);

    ImGui::BeginChild("##ActionsCol", ImVec2(0.0f, panel_h), ImGuiChildFlags_Borders);
    ImGui::TextColored(theme::kAccentBlueHover, "Create New Project");
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::InputText("Project Name", new_name_buf_, sizeof(new_name_buf_));
    ImGui::InputText("Directory", new_dir_buf_, sizeof(new_dir_buf_));
    ImGui::TextColored(
        theme::kTextMuted,
        "Scaffolds project.irige, scenes/main.irige, assets/models/, and scripts/.");
    ImGui::Spacing();
    if (ImGui::Button("Create & Open Project", ImVec2(210.0f, 30.0f))) {
        ProjectManifest created{};
        std::string err;
        const std::filesystem::path tpl_assets = std::filesystem::exists(engine_root_ / "assets")
            ? (engine_root_ / "assets")
            : (exe_dir_ / "assets");
        if (create_project(new_dir_buf_, new_name_buf_, tpl_assets, created, err)) {
            add_recent(history_file_, created);
            selection.manifest = std::move(created);
            selection.confirmed = true;
        } else {
            set_error(err);
        }
    }

    ImGui::Spacing();
    ImGui::Spacing();
    ImGui::TextColored(theme::kAccentBlueHover, "Open Existing Project");
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::InputText("Project Path", open_dir_buf_, sizeof(open_dir_buf_));
    ImGui::TextColored(theme::kTextMuted, "Enter a project folder containing project.irige.");
    ImGui::Spacing();
    if (ImGui::Button("Open Existing Project", ImVec2(210.0f, 30.0f))) {
        ProjectManifest loaded{};
        std::string err;
        if (load_manifest(open_dir_buf_, loaded, err)) {
            add_recent(history_file_, loaded);
            selection.manifest = std::move(loaded);
            selection.confirmed = true;
        } else {
            set_error(err);
        }
    }
    ImGui::EndChild();

    if (error_buf_[0] != '\0') {
        ImGui::Spacing();
        ImGui::TextColored(theme::kErrorRed, "Error: %s", error_buf_);
    }

    ImGui::End();
    return selection;
}

std::optional<ProjectManifest> run_startup_project_manager(
    GLFWwindow* window,
    rhi::IRenderer* renderer,
    const std::filesystem::path& engine_root,
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& history_file) {
    if (!window || !renderer) {
        return std::nullopt;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;

    float xscale = 1.0f;
    float yscale = 1.0f;
    glfwGetWindowContentScale(window, &xscale, &yscale);
    apply_godot_theme(std::max(xscale, yscale));

    if (!ImGui_ImplGlfw_InitForOpenGL(window, true)) {
        ImGui::DestroyContext();
        return std::nullopt;
    }
    if (!ImGui_ImplOpenGL3_Init("#version 450 core")) {
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        return std::nullopt;
    }

    ProjectManager pm;
    pm.configure(engine_root, exe_dir, history_file);

    std::optional<ProjectManifest> result;
    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();
        if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS &&
            (glfwGetKey(window, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS ||
             glfwGetKey(window, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS)) {
            glfwSetWindowShouldClose(window, GLFW_TRUE);
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        const ProjectSelection sel = pm.draw_ui(false);

        ImGui::Render();
        int fb_w = 1;
        int fb_h = 1;
        glfwGetFramebufferSize(window, &fb_w, &fb_h);
        renderer->begin_backbuffer_pass(fb_w, fb_h);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);

        if (sel.confirmed) {
            result = sel.manifest;
            break;
        }
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    return result;
}

}  // namespace irige::editor
