#include "editor/editor_app.hpp"

#include <algorithm>
#include <cstdio>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <ImGuizmo.h>

#include "editor/theme.hpp"

namespace irige::editor {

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
    pipeline_.register_services(runtime_.service_registry());
    blender_bridge_.configure(project_root_);
    blender_bridge_.register_service(runtime_.service_registry());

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
    log_message(IRIGE_LOG_INFO, "[Editor] Modular in-process services workspace ready.");
    return true;
}

void EditorApp::shutdown() noexcept {
    blender_bridge_.shutdown();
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

    (void)blender_bridge_.poll(dt, ctx_);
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
