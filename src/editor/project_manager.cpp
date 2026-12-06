#include "editor/project_manager.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#include "editor/theme.hpp"
#include "rhi/renderer.hpp"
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

std::string unquote_value(std::string_view val) {
    val = trim_sv(val);
    if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
        val.remove_prefix(1);
        val.remove_suffix(1);
    }
    return std::string(val);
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

bool ProjectManager::save_manifest(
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

bool ProjectManager::load_manifest(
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

    // Header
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

    // Built-in Starter Project Banner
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

    // Left: Recent Projects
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

    // Right: Create New Project + Open Existing Project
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
