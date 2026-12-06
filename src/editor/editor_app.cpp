#include "editor/editor_app.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <ImGuizmo.h>

#include "editor/theme.hpp"

namespace irige::editor {

namespace {

constexpr float kToolbarHeight = 44.0f;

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

bool toolbar_toggle_button(
    const char* label,
    bool highlighted,
    const ImVec4& active_col,
    const ImVec4& hover_col) {
    if (highlighted) {
        ImGui::PushStyleColor(ImGuiCol_Button, active_col);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hover_col);
    }
    const bool pressed = ImGui::Button(label);
    if (highlighted) {
        ImGui::PopStyleColor(2);
    }
    return pressed;
}

}  // namespace

EditorApp::~EditorApp() {
    shutdown();
}

void EditorApp::cb_log(void* user, IrigeLogLevel level, const char* msg) noexcept {
    if (auto* self = static_cast<EditorApp*>(user)) {
        self->log_message(level, msg);
    }
}

void EditorApp::cb_mark_dirty(void* user) noexcept {
    if (auto* self = static_cast<EditorApp*>(user)) {
        self->mark_scene_dirty();
    }
}

bool EditorApp::cb_load_scene(void* user, const std::filesystem::path& path) {
    auto* self = static_cast<EditorApp*>(user);
    return self ? self->load_scene(path) : false;
}

void EditorApp::cb_refresh_assets(void* user) {
    if (auto* self = static_cast<EditorApp*>(user)) {
        self->asset_console_panel_.refresh_assets();
    }
}

void EditorApp::cb_record_undo(void* user, const char* label) noexcept {
    if (auto* self = static_cast<EditorApp*>(user)) {
        self->record_undo(label);
    }
}

void EditorApp::cb_mark_continuous_edit(void* user, const char* label) noexcept {
    if (auto* self = static_cast<EditorApp*>(user)) {
        self->mark_continuous_edit(label);
    }
}

void EditorApp::cb_terrain_stats(
    void* user,
    std::uint32_t grid_size,
    std::uint32_t seed,
    float max_height,
    rhi::QualityPreset quality) noexcept {
    auto* self = static_cast<EditorApp*>(user);
    if (!self || !self->pipeline_.renderer()) {
        return;
    }
    const auto* renderer = self->pipeline_.renderer();
    char msg[192];
    std::snprintf(msg, sizeof(msg),
                  "[World] Terrain %s (%ux%u, seed=%u, height=%.1f, %u tris, %.2f MB VRAM)",
                  rhi::quality_preset_name(quality),
                  grid_size, grid_size, seed, max_height,
                  renderer->triangle_count(),
                  static_cast<double>(renderer->vram_bytes()) / (1024.0 * 1024.0));
    self->log_message(IRIGE_LOG_INFO, msg);
}

void EditorApp::log_message(IrigeLogLevel level, const char* msg) noexcept {
    if (msg) {
        console_.push(level, runtime_.elapsed_time(), msg, true);
    }
}

bool EditorApp::init(
    GLFWwindow* window,
    rhi::IRenderer* renderer,
    rhi::QualityPreset initial_quality,
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& engine_root,
    bool persist_layout,
    const ProjectManifest* initial_project,
    const std::filesystem::path& history_file,
    bool force_null_audio) {
    window_ = window;
    exe_dir_ = exe_dir;
    engine_root_ = engine_root;
    active_project_ = (initial_project && !initial_project->root_dir.empty())
        ? *initial_project
        : ProjectManager::starter_project(engine_root_);
    project_root_ = active_project_.root_dir;
    project_manager_.configure(engine_root_, exe_dir_, history_file);
    if (!window_) {
        return false;
    }

    rhi::RenderPipelineInitDesc pipe_desc{};
    pipe_desc.external_renderer = renderer;
    pipe_desc.proc_loader = glfwGetProcAddress;
    pipe_desc.exe_dir = exe_dir_;
    pipe_desc.project_root = project_root_;
    pipe_desc.engine_root = engine_root_;
    pipe_desc.texture_budget = rhi::make_texture_budget_for_preset(initial_quality);
    pipe_desc.log_user_data = this;
    pipe_desc.log_fn = &EditorApp::cb_log;
    if (!pipeline_.init(pipe_desc)) {
        return false;
    }

    runtime::RuntimeHooks rt_hooks{};
    rt_hooks.user_data = this;
    rt_hooks.force_null_audio = force_null_audio;
    rt_hooks.log = &EditorApp::cb_log;
    rt_hooks.on_scene_dirty = &EditorApp::cb_mark_dirty;
    rt_hooks.on_terrain_stats = &EditorApp::cb_terrain_stats;
    pipeline_.fill_runtime_hooks(rt_hooks);
    if (!runtime_.init(exe_dir_, engine_root_, project_root_, initial_quality, rt_hooks)) {
        return false;
    }

    ctx_.window = window_;
    ctx_.runtime = &runtime_;
    ctx_.pipeline = &pipeline_;
    ctx_.profiler = &profiler_;
    ctx_.console = &console_;
    ctx_.selected_node_id = runtime_.scene().terrain_node_id();
    ctx_.actions_user_data = this;
    ctx_.mark_scene_dirty_fn = &EditorApp::cb_mark_dirty;
    ctx_.load_scene_fn = &EditorApp::cb_load_scene;
    ctx_.log_message_fn = &EditorApp::cb_log;
    ctx_.refresh_assets_fn = &EditorApp::cb_refresh_assets;
    ctx_.record_undo_fn = &EditorApp::cb_record_undo;
    ctx_.mark_continuous_edit_fn = &EditorApp::cb_mark_continuous_edit;

    if (initial_project == nullptr || !try_load_project_main_scene()) {
        runtime_.setup_starter_scene();
        current_scene_path_.clear();
        clear_scene_dirty();
        reset_undo_baseline();
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    std::error_code ec;
    if (persist_layout) {
        const auto tmp = std::filesystem::temp_directory_path(ec);
        const std::filesystem::path ini_file = (ec ? exe_dir_ : tmp) / "irige_editor_layout.ini";
        ini_path_ = ini_file.string();
        ini_existed_on_startup_ = std::filesystem::exists(ini_file, ec);
        io.IniFilename = ini_path_.c_str();
    } else {
        ini_path_.clear();
        ini_existed_on_startup_ = false;
        io.IniFilename = nullptr;
    }

    float xscale = 1.0f;
    float yscale = 1.0f;
    glfwGetWindowContentScale(window_, &xscale, &yscale);
    apply_godot_theme(std::max(xscale, yscale));

    if (!ImGui_ImplGlfw_InitForOpenGL(window_, true) || !ImGui_ImplOpenGL3_Init("#version 450 core")) {
        log_message(IRIGE_LOG_ERROR, "[Editor] ImGui backend initialization failed");
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        return false;
    }
    imgui_initialized_ = true;

    asset_console_panel_.configure_paths(project_root_, exe_dir_, engine_root_);
    update_window_title();

    const IrigeEngineProbe probe = irige_core_probe();
    char buf[256];
    std::snprintf(buf, sizeof(buf), "[Core] %s v%u.%u.%u (ABI v%u, %s)",
                  probe.engine_name, probe.version.major, probe.version.minor, probe.version.patch,
                  probe.version.abi_version, probe.core_backend);
    log_message(IRIGE_LOG_INFO, buf);
    if (const auto* r = pipeline_.renderer()) {
        const auto& dev = r->device_info();
        std::snprintf(buf, sizeof(buf), "[RHI/OpenGL45] GPU: %s (%s)", dev.renderer.c_str(), dev.vendor.c_str());
        log_message(IRIGE_LOG_INFO, buf);
    }
    log_message(IRIGE_LOG_INFO, "[Editor] Stage 11 workspace ready (Async Asset Streaming + GPU Texture Compression + Mipmap VRAM Budget).");
    return true;
}

void EditorApp::shutdown() noexcept {
    runtime_.shutdown();
    pipeline_.shutdown();
    if (imgui_initialized_) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        imgui_initialized_ = false;
    }
}

void EditorApp::enter_play_mode() {
    commit_pending_undo();
    runtime_.enter_play_mode();
}
void EditorApp::toggle_pause_mode() { runtime_.toggle_pause_mode(); }

void EditorApp::stop_play_mode() {
    viewport_panel_.reset_interaction();
    ctx_.viewport_looking = false;
    runtime_.stop_play_mode();
}

void EditorApp::reload_scripts() {
    runtime_.reload_scripts();
    asset_console_panel_.refresh_assets();
}

void EditorApp::set_wireframe(bool enabled) noexcept { pipeline_.set_wireframe(enabled); }
void EditorApp::respawn_swarm() { runtime_.respawn_swarm(); }
void EditorApp::frame_selected_node() noexcept { viewport_panel_.frame_selected_node(ctx_); }

void EditorApp::select_default_node_after_load() noexcept {
    const auto& sc = runtime_.scene();
    if (sc.sample_pillar_node_id() != scene::kInvalidNodeId) {
        ctx_.selected_node_id = sc.sample_pillar_node_id();
    } else if (sc.terrain_node_id() != scene::kInvalidNodeId) {
        ctx_.selected_node_id = sc.terrain_node_id();
    } else {
        ctx_.selected_node_id = sc.root_id();
    }
}

bool EditorApp::new_scene() {
    viewport_panel_.cancel_focus_animation();
    if (!runtime_.new_scene()) {
        return false;
    }
    select_default_node_after_load();
    current_scene_path_.clear();
    clear_scene_dirty();
    reset_undo_baseline();
    return true;
}

bool EditorApp::save_scene(const std::filesystem::path& path) {
    if (path.empty()) {
        log_message(IRIGE_LOG_ERROR, "[Scene] Cannot save to empty scene path");
        return false;
    }
    commit_pending_undo();
    const std::filesystem::path resolved = path.is_absolute() ? path : (project_root_ / path);
    if (!runtime_.save_scene(resolved)) {
        return false;
    }
    current_scene_path_ = resolved;
    clear_scene_dirty();
    asset_console_panel_.refresh_assets();
    return true;
}

bool EditorApp::load_scene(const std::filesystem::path& path) {
    if (path.empty()) {
        log_message(IRIGE_LOG_ERROR, "[Scene] Empty scene load path");
        return false;
    }
    viewport_panel_.reset_interaction();

    std::error_code ec;
    std::filesystem::path resolved = path;
    if (!resolved.is_absolute()) {
        const std::string found = runtime_.resolve_asset_file(path.string());
        resolved = std::filesystem::exists(found, ec) ? std::filesystem::path(found) : (project_root_ / path);
    }
    if (!runtime_.load_scene(resolved)) {
        return false;
    }
    select_default_node_after_load();
    current_scene_path_ = resolved;
    clear_scene_dirty();
    reset_undo_baseline();
    if (imgui_initialized_) {
        asset_console_panel_.refresh_assets();
    }
    return true;
}

bool EditorApp::try_load_project_main_scene() {
    if (active_project_.main_scene.empty()) {
        return false;
    }
    std::error_code ec;
    const std::filesystem::path candidate = project_root_ / active_project_.main_scene;
    const std::string resolved = runtime_.resolve_asset_file(active_project_.main_scene);
    const std::filesystem::path target = std::filesystem::exists(candidate, ec)
        ? candidate
        : std::filesystem::path(resolved);
    return std::filesystem::exists(target, ec) && load_scene(target);
}

void EditorApp::present_imgui_frame() noexcept {
    {
        core::ScopedProfilePass ui_render_scope(&profiler_, core::ProfilePass::EditorUi);
        ImGui::Render();
        int fb_w = 1;
        int fb_h = 1;
        glfwGetFramebufferSize(window_, &fb_w, &fb_h);
        pipeline_.begin_backbuffer_pass(fb_w, fb_h);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    }
    glfwSwapBuffers(window_);
    profiler_.end_frame();
}

bool EditorApp::switch_project(const ProjectManifest& project) {
    if (runtime_.simulation_state() != runtime::SimulationState::Stopped) {
        stop_play_mode();
    }
    active_project_ = project;
    project_root_ = project.root_dir.empty() ? engine_root_ : project.root_dir;
    runtime_.set_project_paths(project_root_, exe_dir_, engine_root_);
    pipeline_.set_project_paths(project_root_, exe_dir_, engine_root_);
    pipeline_.clear_model_cache();

    if (!try_load_project_main_scene()) {
        new_scene();
    }
    asset_console_panel_.set_project_root(project_root_);
    export_dir_buf_[0] = '\0';
    has_export_result_ = false;
    update_window_title();

    char msg[256];
    std::snprintf(msg, sizeof(msg), "[Project] Switched to '%s'", active_project_.name.c_str());
    log_message(IRIGE_LOG_INFO, msg);
    return true;
}

void EditorApp::update_window_title() noexcept {
    if (!window_) {
        return;
    }
    const std::string scene_label = current_scene_path_.empty()
        ? std::string("Untitled.irige")
        : current_scene_path_.filename().string();
    char title_buf[256];
    std::snprintf(title_buf, sizeof(title_buf), "Irige Game Engine | %s - %s%s",
                  active_project_.name.empty() ? "Project" : active_project_.name.c_str(),
                  scene_label.c_str(),
                  ctx_.scene_dirty ? "*" : "");
    if (std::strcmp(title_buf, last_window_title_) != 0) {
        copy_cstr(last_window_title_, sizeof(last_window_title_), title_buf);
        glfwSetWindowTitle(window_, last_window_title_);
    }
}

void EditorApp::mark_scene_dirty() noexcept {
    if (!ctx_.scene_dirty) {
        ctx_.scene_dirty = true;
        update_window_title();
    }
}

void EditorApp::clear_scene_dirty() noexcept {
    ctx_.scene_dirty = false;
    update_window_title();
}

void EditorApp::open_scene_dialog() {
    scene_dialog_.open_load(current_scene_path_, project_root_, engine_root_);
}

void EditorApp::open_export_dialog() {
    if (export_dir_buf_[0] == '\0') {
        std::filesystem::path default_dir = project_root_ / "export";
        copy_cstr(export_dir_buf_, sizeof(export_dir_buf_), default_dir.string());
    }
    has_export_result_ = false;
    last_export_result_ = {};
    export_modal_request_ = true;
}

void EditorApp::reset_undo_baseline() noexcept {
    has_pending_undo_ = false;
    pending_undo_label_[0] = '\0';
    undo_stack_.reset_from_scene(
        runtime_.scene(),
        runtime_.camera(),
        ctx_.selected_node_id,
        ctx_.added_node_counter);
}

void EditorApp::record_undo(const char* label) noexcept {
    if (runtime_.simulation_state() != SimulationState::Stopped) {
        return;
    }
    has_pending_undo_ = false;
    pending_undo_label_[0] = '\0';
    const std::string_view safe_label = (label && *label) ? std::string_view(label) : std::string_view("Edit");
    undo_stack_.push_from_scene(
        runtime_.scene(),
        runtime_.camera(),
        ctx_.selected_node_id,
        ctx_.added_node_counter,
        safe_label);
}

void EditorApp::mark_continuous_edit(const char* label) noexcept {
    if (runtime_.simulation_state() != SimulationState::Stopped) {
        return;
    }
    has_pending_undo_ = true;
    const std::string_view safe_label = (label && *label) ? std::string_view(label) : std::string_view("Edit");
    copy_cstr(pending_undo_label_, sizeof(pending_undo_label_), safe_label);
}

void EditorApp::commit_pending_undo() noexcept {
    if (!has_pending_undo_) {
        return;
    }
    has_pending_undo_ = false;
    if (runtime_.simulation_state() != SimulationState::Stopped) {
        return;
    }
    undo_stack_.push_from_scene(
        runtime_.scene(),
        runtime_.camera(),
        ctx_.selected_node_id,
        ctx_.added_node_counter,
        pending_undo_label_);
    pending_undo_label_[0] = '\0';
}

bool EditorApp::undo() {
    if (runtime_.simulation_state() != SimulationState::Stopped || !undo_stack_.can_undo()) {
        return false;
    }
    has_pending_undo_ = false;
    pending_undo_label_[0] = '\0';

    scene::NodeId restored_sel = scene::kInvalidNodeId;
    std::uint32_t restored_counter = ctx_.added_node_counter;
    const scene::SceneSnapshot* prev = undo_stack_.undo(
        runtime_.scene(), runtime_.camera(), restored_sel, restored_counter);
    if (!prev) {
        return false;
    }
    ctx_.selected_node_id = restored_sel;
    ctx_.added_node_counter = restored_counter;
    runtime_.sync_after_snapshot_restore(*prev);
    mark_scene_dirty();
    return true;
}

bool EditorApp::redo() {
    if (runtime_.simulation_state() != SimulationState::Stopped || !undo_stack_.can_redo()) {
        return false;
    }
    has_pending_undo_ = false;
    pending_undo_label_[0] = '\0';

    scene::NodeId restored_sel = scene::kInvalidNodeId;
    std::uint32_t restored_counter = ctx_.added_node_counter;
    const scene::SceneSnapshot* prev = undo_stack_.redo(
        runtime_.scene(), runtime_.camera(), restored_sel, restored_counter);
    if (!prev) {
        return false;
    }
    ctx_.selected_node_id = restored_sel;
    ctx_.added_node_counter = restored_counter;
    runtime_.sync_after_snapshot_restore(*prev);
    mark_scene_dirty();
    return true;
}

ExportResult EditorApp::export_game(const std::filesystem::path& output_dir) {
    ExportRequest req{};
    req.project = active_project_;
    if (req.project.root_dir.empty()) {
        req.project.root_dir = project_root_;
    }
    req.output_dir = output_dir;
    req.exe_dir = exe_dir_;
    req.engine_root = engine_root_;
    req.active_scene = &runtime_.scene();
    req.active_camera = &runtime_.camera();

    ExportResult res = GameExporter::export_project(req);
    last_export_result_ = res;
    has_export_result_ = true;

    char msg[512];
    if (res.success) {
        std::snprintf(msg, sizeof(msg),
                      "[Export] Packaged %zu files (%.2f MB) -> '%s'",
                      res.files_copied,
                      static_cast<double>(res.total_bytes) / (1024.0 * 1024.0),
                      res.runtime_binary.string().c_str());
        log_message(IRIGE_LOG_INFO, msg);
    } else {
        std::snprintf(msg, sizeof(msg), "[Export] Failed: %s", res.error_message.c_str());
        log_message(IRIGE_LOG_ERROR, msg);
    }
    return res;
}

void EditorApp::draw_export_modal() {
    if (export_modal_request_) {
        ImGui::OpenPopup("Export Game");
        export_modal_request_ = false;
    }
    if (!ImGui::BeginPopupModal("Export Game", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }

    ImGui::Text("Project: %s", active_project_.name.empty() ? "Irige Project" : active_project_.name.c_str());
    ImGui::TextColored(
        theme::kTextMuted,
        "Main Scene: %s",
        active_project_.main_scene.empty() ? "assets/scenes/default.irige" : active_project_.main_scene.c_str());
    ImGui::Separator();

    ImGui::SetNextItemWidth(420.0f);
    ImGui::InputText("Output Directory", export_dir_buf_, sizeof(export_dir_buf_));

    if (has_export_result_) {
        if (last_export_result_.success) {
            ImGui::TextColored(
                theme::kSuccessGreen,
                "Exported %zu files (%.2f MB) successfully.",
                last_export_result_.files_copied,
                static_cast<double>(last_export_result_.total_bytes) / (1024.0 * 1024.0));
        } else {
            ImGui::TextColored(theme::kErrorRed, "%s", last_export_result_.error_message.c_str());
        }
    }

    ImGui::Separator();
    if (ImGui::Button("Export", ImVec2(120.0f, 0.0f))) {
        (void)export_game(std::filesystem::path(export_dir_buf_));
    }
    ImGui::SameLine();
    if (ImGui::Button("Close", ImVec2(120.0f, 0.0f))) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void EditorApp::save_scene_current_or_prompt() {
    if (!current_scene_path_.empty()) {
        save_scene(current_scene_path_);
    } else {
        scene_dialog_.open_save_as(current_scene_path_, project_root_);
    }
}

void EditorApp::build_default_dock_layout(unsigned int dockspace_id, float width, float height) {
    const ImGuiID root = static_cast<ImGuiID>(dockspace_id);
    ImGui::DockBuilderRemoveNode(root);
    ImGui::DockBuilderAddNode(root, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(root, ImVec2(width, height));

    ImGuiID dock_main = root;
    ImGuiID dock_left = 0;
    ImGuiID dock_right = 0;
    ImGuiID dock_bottom = 0;

    ImGui::DockBuilderSplitNode(dock_main, ImGuiDir_Left, 0.20f, &dock_left, &dock_main);
    ImGui::DockBuilderSplitNode(dock_main, ImGuiDir_Right, 0.26f, &dock_right, &dock_main);
    ImGui::DockBuilderSplitNode(dock_main, ImGuiDir_Down, 0.27f, &dock_bottom, &dock_main);

    ImGui::DockBuilderDockWindow("Scene Tree", dock_left);
    ImGui::DockBuilderDockWindow("3D Viewport", dock_main);
    ImGui::DockBuilderDockWindow("Inspector", dock_right);
    ImGui::DockBuilderDockWindow("Assets & Console", dock_bottom);
    ImGui::DockBuilderFinish(root);
}

void EditorApp::draw_main_menu_bar() {
    if (!ImGui::BeginMainMenuBar()) {
        return;
    }
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("New Scene")) {
            new_scene();
        }
        if (ImGui::MenuItem("Open Scene...", "Ctrl+O")) {
            open_scene_dialog();
        }
        if (ImGui::MenuItem("Save Scene", "Ctrl+S")) {
            save_scene_current_or_prompt();
        }
        if (ImGui::MenuItem("Save Scene As...")) {
            scene_dialog_.open_save_as(current_scene_path_, project_root_);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Quit", "Ctrl+Q") && window_) {
            glfwSetWindowShouldClose(window_, GLFW_TRUE);
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        const bool stopped = (runtime_.simulation_state() == SimulationState::Stopped);
        const char* u_lbl = undo_stack_.undo_label();
        const char* r_lbl = undo_stack_.redo_label();
        char undo_item[96];
        char redo_item[96];
        if (stopped && undo_stack_.can_undo() && u_lbl && *u_lbl) {
            std::snprintf(undo_item, sizeof(undo_item), "Undo %s", u_lbl);
        } else {
            std::snprintf(undo_item, sizeof(undo_item), "Undo");
        }
        if (stopped && undo_stack_.can_redo() && r_lbl && *r_lbl) {
            std::snprintf(redo_item, sizeof(redo_item), "Redo %s", r_lbl);
        } else {
            std::snprintf(redo_item, sizeof(redo_item), "Redo");
        }

        ImGui::BeginDisabled(!stopped || !undo_stack_.can_undo());
        if (ImGui::MenuItem(undo_item, "Ctrl+Z")) {
            undo();
        }
        ImGui::EndDisabled();

        ImGui::BeginDisabled(!stopped || !undo_stack_.can_redo());
        if (ImGui::MenuItem(redo_item, "Ctrl+Y")) {
            redo();
        }
        ImGui::EndDisabled();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Project")) {
        if (ImGui::MenuItem("Project Manager...")) {
            project_manager_.refresh_recent();
            project_manager_open_ = true;
        }
        if (ImGui::MenuItem("Export Game...")) {
            open_export_dialog();
        }
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
}

void EditorApp::draw_dockspace() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 dock_pos(vp->WorkPos.x, vp->WorkPos.y + kToolbarHeight);
    const ImVec2 dock_size(vp->WorkSize.x, std::max(1.0f, vp->WorkSize.y - kToolbarHeight));

    ImGui::SetNextWindowPos(dock_pos);
    ImGui::SetNextWindowSize(dock_size);
    ImGui::SetNextWindowViewport(vp->ID);

    constexpr ImGuiWindowFlags host_flags =
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::Begin("##IrigeDockspaceHost", nullptr, host_flags);
    ImGui::PopStyleVar(3);

    const ImGuiID dockspace_id = ImGui::GetID("IrigeEditorDockSpace");
    if (!layout_initialized_ && dock_size.x > 100.0f && dock_size.y > 100.0f) {
        layout_initialized_ = true;
        const bool missing_bottom_panel =
            (ImGui::FindWindowSettingsByID(ImHashStr("Assets & Console")) == nullptr);
        if (!ini_existed_on_startup_ || missing_bottom_panel || ImGui::DockBuilderGetNode(dockspace_id) == nullptr) {
            build_default_dock_layout(dockspace_id, dock_size.x, dock_size.y);
        }
    }
    ImGui::DockSpace(dockspace_id, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_None);
    ImGui::End();
}

void EditorApp::draw_top_toolbar(const core::LinearArena& frame_arena, const core::FrameTimer& timer) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x, kToolbarHeight));
    ImGui::SetNextWindowViewport(vp->ID);

    constexpr ImGuiWindowFlags tb_flags =
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 7.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.094f, 0.110f, 0.137f, 1.0f));
    ImGui::Begin("##IrigeTopToolbar", nullptr, tb_flags);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);

    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(theme::kAccentBlueHover, "IRIGE");
    ImGui::SameLine(0.0f, 14.0f);

    const auto sim_state = runtime_.simulation_state();
    const bool is_playing = (sim_state == SimulationState::Playing);
    const bool is_paused = (sim_state == SimulationState::Paused);
    const bool is_stopped = (sim_state == SimulationState::Stopped);

    if (toolbar_toggle_button(is_playing ? "Playing" : "Play", is_playing,
                              ImVec4(0.18f, 0.48f, 0.30f, 1.0f), ImVec4(0.22f, 0.56f, 0.36f, 1.0f))) {
        enter_play_mode();
    }
    ImGui::SameLine();

    ImGui::BeginDisabled(is_stopped);
    if (toolbar_toggle_button(is_paused ? "Resume" : "Pause", is_paused,
                              ImVec4(0.62f, 0.45f, 0.15f, 1.0f), ImVec4(0.72f, 0.52f, 0.18f, 1.0f))) {
        toggle_pause_mode();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();

    ImGui::BeginDisabled(is_stopped);
    if (ImGui::Button("Stop")) {
        stop_play_mode();
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0.0f, 16.0f);

    if (ImGui::Button("Reload Scripts")) {
        reload_scripts();
    }
    ImGui::SameLine();

    const bool wireframe = pipeline_.is_wireframe();
    if (toolbar_toggle_button(wireframe ? "Wireframe" : "Shaded", wireframe,
                              theme::kAccentBlueActive, theme::kAccentBlue)) {
        set_wireframe(!wireframe);
    }
    ImGui::SameLine(0.0f, 14.0f);

    auto gizmo_btn = [&](const char* label, GizmoOperation op) {
        if (toolbar_toggle_button(label, ctx_.gizmo_op == op, theme::kAccentBlueActive, theme::kAccentBlue)) {
            ctx_.gizmo_op = op;
        }
        ImGui::SameLine();
    };
    gizmo_btn("Move [W]", GizmoOperation::Translate);
    gizmo_btn("Rotate [E]", GizmoOperation::Rotate);
    gizmo_btn("Scale [R]", GizmoOperation::Scale);

    if (ImGui::Button(ctx_.gizmo_world_space ? "World" : "Local")) {
        ctx_.gizmo_world_space = !ctx_.gizmo_world_space;
    }
    ImGui::SameLine();

    if (toolbar_toggle_button("Snap", ctx_.gizmo_snap, theme::kAccentBlueActive, theme::kAccentBlue)) {
        ctx_.gizmo_snap = !ctx_.gizmo_snap;
    }

    const auto stats = pipeline_.last_stats();
    char pill_buf[192];
    std::snprintf(pill_buf, sizeof(pill_buf),
                  "%.0f FPS  |  %.2f ms  |  Draws: %u  |  %u / %u Entities  |  Arena: %zu B",
                  timer.smoothed_fps(), timer.smoothed_ms(), stats.draw_calls,
                  stats.visible_entities, runtime_.last_total_entities(), frame_arena.used_bytes());

    const ImGuiStyle& style = ImGui::GetStyle();
    const float pill_w = ImGui::CalcTextSize(pill_buf).x + style.FramePadding.x * 2.0f;
    const float right_x = ImGui::GetWindowWidth() - pill_w - style.WindowPadding.x;
    if (right_x > ImGui::GetCursorPosX() + 12.0f) {
        ImGui::SameLine(right_x);
        toolbar_toggle_button(pill_buf, true, ImVec4(0.137f, 0.165f, 0.212f, 1.0f),
                              ImVec4(0.137f, 0.165f, 0.212f, 1.0f));
    }
    ImGui::End();
}

void EditorApp::tick_and_render(core::LinearArena& frame_arena, core::FrameTimer& timer) {
    profiler_.begin_frame();
    const double dt = timer.tick();
    runtime_.advance_elapsed(dt);
    frame_arena.reset();

    ctx_.frame_arena = &frame_arena;
    ctx_.timer = &timer;
    ctx_.frame_dt = dt;

    glfwPollEvents();
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
    ImGuizmo::BeginFrame();

    const ImGuiIO& io = ImGui::GetIO();
    const bool ctrl_held =
        (glfwGetKey(window_, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS) ||
        (glfwGetKey(window_, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS);
    if (ctrl_held && glfwGetKey(window_, GLFW_KEY_Q) == GLFW_PRESS) {
        glfwSetWindowShouldClose(window_, GLFW_TRUE);
    }

    if (project_manager_open_) {
        if (glfwGetKey(window_, GLFW_KEY_ESCAPE) == GLFW_PRESS) {
            project_manager_open_ = false;
        }
        const ProjectSelection sel = project_manager_.draw_ui(true);
        if (sel.cancelled) {
            project_manager_open_ = false;
        } else if (sel.confirmed) {
            project_manager_open_ = false;
            switch_project(sel.manifest);
        }
        present_imgui_frame();
        return;
    }

    if (glfwGetKey(window_, GLFW_KEY_ESCAPE) == GLFW_PRESS && viewport_panel_.is_looking()) {
        viewport_panel_.reset_interaction();
        ctx_.viewport_looking = false;
    }

    const bool ctrl_s = !io.WantTextInput && ctrl_held && (glfwGetKey(window_, GLFW_KEY_S) == GLFW_PRESS);
    if (ctrl_s && !prev_ctrl_s_) {
        save_scene_current_or_prompt();
    }
    prev_ctrl_s_ = ctrl_s;

    const bool ctrl_o = !io.WantTextInput && ctrl_held && (glfwGetKey(window_, GLFW_KEY_O) == GLFW_PRESS);
    if (ctrl_o && !prev_ctrl_o_) {
        open_scene_dialog();
    }
    prev_ctrl_o_ = ctrl_o;

    const bool shift_held =
        (glfwGetKey(window_, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS) ||
        (glfwGetKey(window_, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS);
    const bool stopped_for_undo = (runtime_.simulation_state() == SimulationState::Stopped);
    const bool undo_chord =
        stopped_for_undo && !io.WantTextInput && !ImGui::IsAnyItemActive() &&
        ctrl_held && !shift_held && (glfwGetKey(window_, GLFW_KEY_Z) == GLFW_PRESS);
    const bool redo_chord =
        stopped_for_undo && !io.WantTextInput && !ImGui::IsAnyItemActive() &&
        ctrl_held && ((glfwGetKey(window_, GLFW_KEY_Y) == GLFW_PRESS) ||
                      (shift_held && glfwGetKey(window_, GLFW_KEY_Z) == GLFW_PRESS));

    if (undo_chord && !prev_ctrl_z_) {
        undo();
    }
    if (redo_chord && !prev_ctrl_y_) {
        redo();
    }
    prev_ctrl_z_ = undo_chord;
    prev_ctrl_y_ = redo_chord;

    const bool f1 = !io.WantTextInput && (glfwGetKey(window_, GLFW_KEY_F1) == GLFW_PRESS);
    if (f1 && !prev_f1_) {
        set_wireframe(!pipeline_.is_wireframe());
    }
    prev_f1_ = f1;

    {
        core::ScopedProfilePass ui_pre_scope(&profiler_, core::ProfilePass::EditorUi);
        draw_main_menu_bar();
        draw_dockspace();
        scene_tree_panel_.draw(ctx_);
        inspector_panel_.draw(ctx_);
    }

    runtime_.flush_dirty_terrain();
    pipeline_.pump_streaming_uploads(&runtime_, 1u);
    viewport_panel_.draw(ctx_);

    {
        core::ScopedProfilePass ui_post_scope(&profiler_, core::ProfilePass::EditorUi);
        asset_console_panel_.draw(ctx_);
        draw_top_toolbar(frame_arena, timer);

        const SceneDialogResult dlg = scene_dialog_.draw();
        if (dlg.load_requested) {
            if (load_scene(dlg.path)) {
                ImGui::CloseCurrentPopup();
            } else {
                scene_dialog_.set_error("Failed to load scene file (see Console).");
            }
        } else if (dlg.save_requested) {
            if (save_scene(dlg.path)) {
                ImGui::CloseCurrentPopup();
            } else {
                scene_dialog_.set_error("Failed to save scene (see Console).");
            }
        }
        draw_export_modal();
    }

    if (has_pending_undo_ &&
        !ImGui::IsAnyItemActive() &&
        !ImGuizmo::IsUsing() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
        commit_pending_undo();
    }

    present_imgui_frame();
}

}  // namespace irige::editor
