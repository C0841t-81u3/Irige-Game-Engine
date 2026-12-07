#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include "core/arena.hpp"
#include "core/timer.hpp"
#include "irige/c_api.h"
#include "rhi/render_pipeline.hpp"
#include "rhi/renderer.hpp"
#include "runtime/engine_runtime.hpp"
#include "scene/project_manifest.hpp"

namespace {

struct CliOptions {
    std::string project_dir{};
    int width{1280};
    int height{720};
    bool fullscreen{false};
    bool null_audio{false};
    bool quality_specified{false};
    std::uint64_t max_frames{0};
    irige::rhi::QualityPreset quality{irige::rhi::QualityPreset::Medium};
};

struct ScrollState {
    irige::runtime::EngineRuntime* runtime{nullptr};
};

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

std::filesystem::path resolve_engine_root(const std::filesystem::path& exe_dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path cwd = fs::current_path(ec);
    if (fs::exists(cwd / "shaders", ec)) {
        return cwd;
    }
    fs::path probe = exe_dir;
    for (int i = 0; i < 4; ++i) {
        if (fs::exists(probe / "shaders", ec)) {
            return probe;
        }
        if (!probe.has_parent_path() || probe == probe.root_path()) {
            break;
        }
        probe = probe.parent_path();
    }
    return exe_dir.empty() ? cwd : exe_dir;
}

bool parse_int_arg(const char* text, int& out_val) noexcept {
    if (!text || !*text) {
        return false;
    }
    char* end = nullptr;
    const long parsed = std::strtol(text, &end, 10);
    if (end == text || *end != '\0' || parsed <= 0 || parsed > 16384) {
        return false;
    }
    out_val = static_cast<int>(parsed);
    return true;
}

bool parse_u64_arg(const char* text, std::uint64_t& out_val) noexcept {
    if (!text || !*text) {
        return false;
    }
    char* end = nullptr;
    const unsigned long long parsed = std::strtoull(text, &end, 10);
    if (end == text || *end != '\0') {
        return false;
    }
    out_val = static_cast<std::uint64_t>(parsed);
    return true;
}

CliOptions parse_cli(int argc, char** argv) {
    CliOptions opts{};
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--project" && i + 1 < argc) {
            opts.project_dir = argv[++i];
        } else if (arg == "--width" && i + 1 < argc) {
            int w = 0;
            if (parse_int_arg(argv[++i], w)) {
                opts.width = std::clamp(w, 320, 7680);
            }
        } else if (arg == "--height" && i + 1 < argc) {
            int h = 0;
            if (parse_int_arg(argv[++i], h)) {
                opts.height = std::clamp(h, 240, 4320);
            }
        } else if (arg == "--max-frames" && i + 1 < argc) {
            std::uint64_t mf = 0;
            if (parse_u64_arg(argv[++i], mf)) {
                opts.max_frames = mf;
            }
        } else if (arg == "--fullscreen") {
            opts.fullscreen = true;
        } else if (arg == "--null-audio") {
            opts.null_audio = true;
        } else if (arg == "--quality" && i + 1 < argc) {
            const std::string_view q(argv[++i]);
            if (q == "low") {
                opts.quality = irige::rhi::QualityPreset::Low;
                opts.quality_specified = true;
            } else if (q == "medium") {
                opts.quality = irige::rhi::QualityPreset::Medium;
                opts.quality_specified = true;
            } else if (q == "high") {
                opts.quality = irige::rhi::QualityPreset::High;
                opts.quality_specified = true;
            } else if (q == "ultra") {
                opts.quality = irige::rhi::QualityPreset::Ultra;
                opts.quality_specified = true;
            }
        }
    }
    return opts;
}

void runtime_log_cb(void* /*user*/, IrigeLogLevel level, const char* msg) noexcept {
    if (!msg) {
        return;
    }
    const char* tag = "INFO";
    if (level == IRIGE_LOG_WARN) {
        tag = "WARN";
    } else if (level == IRIGE_LOG_ERROR) {
        tag = "ERROR";
    }
    std::FILE* stream = (level == IRIGE_LOG_ERROR) ? stderr : stdout;
    std::fprintf(stream, "[%s] %s\n", tag, msg);
}

void scroll_callback(GLFWwindow* window, double /*xoffset*/, double yoffset) {
    auto* scroll_state = static_cast<ScrollState*>(glfwGetWindowUserPointer(window));
    if (!scroll_state || !scroll_state->runtime || yoffset == 0.0) {
        return;
    }
    auto& rt = *scroll_state->runtime;
    if (rt.is_follow_camera_active()) {
        if (auto* follow = rt.find_follow_character()) {
            follow->character.arm_length = std::clamp(
                follow->character.arm_length - static_cast<float>(yoffset) * 0.6f,
                2.0f,
                18.0f);
        }
    } else {
        rt.camera().adjust_fov(static_cast<float>(yoffset));
    }
}

}  // namespace

int main(int argc, char** argv) {
    namespace fs = std::filesystem;

    const CliOptions opts = parse_cli(argc, argv);
    const fs::path exe_dir = resolve_exe_dir(argc > 0 ? argv[0] : nullptr);
    const fs::path engine_root = resolve_engine_root(exe_dir);

    const IrigeEngineProbe probe = irige_core_probe();
    std::printf(
        "[Core] %s Standalone Runtime v%u.%u.%u (ABI v%u, %s)\n",
        probe.engine_name,
        probe.version.major,
        probe.version.minor,
        probe.version.patch,
        probe.version.abi_version,
        probe.core_backend);

    irige::scene::ProjectManifest manifest{};
    std::string manifest_err;
    if (!opts.project_dir.empty()) {
        if (!irige::scene::load_project_manifest(opts.project_dir, manifest, manifest_err)) {
            std::fprintf(stderr, "[Runtime] Failed to load project '%s': %s\n",
                         opts.project_dir.c_str(), manifest_err.c_str());
            return 1;
        }
    } else {
        std::error_code ec;
        const fs::path cwd = fs::current_path(ec);
        if (fs::exists(cwd / "project.irige", ec)) {
            if (!irige::scene::load_project_manifest(cwd, manifest, manifest_err)) {
                std::fprintf(stderr, "[Runtime] Failed loading ./project.irige: %s\n", manifest_err.c_str());
                return 1;
            }
        } else if (fs::exists(exe_dir / "project.irige", ec)) {
            if (!irige::scene::load_project_manifest(exe_dir, manifest, manifest_err)) {
                std::fprintf(stderr, "[Runtime] Failed loading executable project.irige: %s\n",
                             manifest_err.c_str());
                return 1;
            }
        } else {
            manifest = irige::scene::starter_project_manifest(engine_root);
        }
    }

    const fs::path project_root = manifest.root_dir.empty() ? engine_root : manifest.root_dir;

    if (!glfwInit()) {
        std::fprintf(stderr, "[Runtime] Failed to initialize GLFW\n");
        return 1;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    GLFWmonitor* monitor = nullptr;
    int win_w = opts.width;
    int win_h = opts.height;
    if (opts.fullscreen) {
        monitor = glfwGetPrimaryMonitor();
        if (monitor) {
            if (const GLFWvidmode* mode = glfwGetVideoMode(monitor)) {
                win_w = mode->width;
                win_h = mode->height;
            }
        }
    }

    char title_buf[256];
    std::snprintf(title_buf, sizeof(title_buf), "Irige Runtime | %s",
                  manifest.name.empty() ? "Game" : manifest.name.c_str());

    GLFWwindow* window = glfwCreateWindow(win_w, win_h, title_buf, monitor, nullptr);
    if (!window) {
        std::fprintf(stderr, "[Runtime] Failed to create OpenGL 4.5 window\n");
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    auto pipeline = std::make_unique<irige::rhi::RenderPipeline>();
    irige::rhi::RenderPipelineInitDesc pipe_desc{};
    pipe_desc.proc_loader = glfwGetProcAddress;
    pipe_desc.exe_dir = exe_dir;
    pipe_desc.project_root = project_root;
    pipe_desc.engine_root = engine_root;
    pipe_desc.use_offscreen_fbo = false;
    pipe_desc.initial_shadow_res = irige::rhi::shadow_resolution_for_preset(opts.quality);
    pipe_desc.initial_shadow_pcf_radius = irige::rhi::shadow_pcf_radius_for_preset(opts.quality);
    pipe_desc.texture_budget = irige::rhi::make_texture_budget_for_preset(opts.quality);
    pipe_desc.log_fn = &runtime_log_cb;
    if (!pipeline->init(pipe_desc)) {
        std::fprintf(stderr, "[Runtime] RenderPipeline initialization failed\n");
        pipeline.reset();
        glfwDestroyWindow(window);
        glfwTerminate();
        return 1;
    }

    auto runtime = std::make_unique<irige::runtime::EngineRuntime>();
    irige::runtime::RuntimeHooks hooks{};
    hooks.force_null_audio = opts.null_audio;
    hooks.log = &runtime_log_cb;
    pipeline->fill_runtime_hooks(hooks);

    if (!runtime->init(exe_dir, engine_root, project_root, opts.quality, hooks)) {
        std::fprintf(stderr, "[Runtime] EngineRuntime initialization failed\n");
        runtime.reset();
        pipeline->shutdown();
        pipeline.reset();
        glfwDestroyWindow(window);
        glfwTerminate();
        return 1;
    }
    pipeline->register_services(runtime->service_registry());

    bool scene_loaded = false;
    if (!manifest.main_scene.empty()) {
        std::error_code ec;
        const fs::path raw_main(manifest.main_scene);
        fs::path scene_path = raw_main.is_absolute() ? raw_main : (project_root / raw_main);
        if (!fs::exists(scene_path, ec)) {
            scene_path = runtime->resolve_asset_file(manifest.main_scene);
        }
        if (fs::exists(scene_path, ec)) {
            scene_loaded = runtime->load_scene(scene_path);
        }
    }
    if (!scene_loaded) {
        runtime->setup_starter_scene();
    }
    if (opts.quality_specified) {
        const int shadow_res = irige::rhi::shadow_resolution_for_preset(opts.quality);
        runtime->scene().sun().shadow_resolution = static_cast<std::uint32_t>(shadow_res);
        pipeline->resize_shadow_map(shadow_res);
        pipeline->set_shadow_pcf_radius(irige::rhi::shadow_pcf_radius_for_preset(opts.quality));
        pipeline->set_texture_budget(irige::rhi::make_texture_budget_for_preset(opts.quality));
        const auto lods = irige::rhi::lod_distances_for_preset(
            opts.quality,
            runtime->scene().swarm().lod1_distance,
            runtime->scene().swarm().lod2_distance);
        runtime->scene().swarm().lod1_distance = lods.lod1;
        runtime->scene().swarm().lod2_distance = lods.lod2;
    }
    if (opts.max_frames > 0) {
        pipeline->flush_streaming_uploads(runtime.get());
    }

    runtime->enter_play_mode();

    ScrollState scroll_state{runtime.get()};
    glfwSetWindowUserPointer(window, &scroll_state);
    glfwSetScrollCallback(window, &scroll_callback);

    bool cursor_locked = true;
    glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
    bool first_mouse = true;
    double last_mouse_x = 0.0;
    double last_mouse_y = 0.0;
    bool prev_tab = false;
    bool prev_space = false;

    irige::core::LinearArena frame_arena(16u * 1024u * 1024u);
    irige::core::FrameTimer timer(1.0 / 60.0);
    std::uint64_t frame_num = 0;

    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();
        timer.tick();
        runtime->advance_elapsed(timer.delta_seconds());
        frame_arena.reset();

        if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS) {
            glfwSetWindowShouldClose(window, GLFW_TRUE);
            continue;
        }

        const bool tab_down = (glfwGetKey(window, GLFW_KEY_TAB) == GLFW_PRESS);
        if (tab_down && !prev_tab) {
            cursor_locked = !cursor_locked;
            glfwSetInputMode(window, GLFW_CURSOR,
                             cursor_locked ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
            first_mouse = true;
        }
        prev_tab = tab_down;

        if (cursor_locked) {
            double mx = 0.0;
            double my = 0.0;
            glfwGetCursorPos(window, &mx, &my);
            if (first_mouse) {
                last_mouse_x = mx;
                last_mouse_y = my;
                first_mouse = false;
            } else {
                const float dx = static_cast<float>(mx - last_mouse_x);
                const float dy = static_cast<float>(my - last_mouse_y);
                last_mouse_x = mx;
                last_mouse_y = my;
                if (dx != 0.0f || dy != 0.0f) {
                    if (runtime->is_follow_camera_active()) {
                        runtime->orbit_follow_camera(dx * 0.12f, dy * 0.12f);
                    } else {
                        runtime->camera().rotate(dx, dy);
                    }
                }
            }
        }

        const float fwd = (glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS ? 1.0f : 0.0f)
                        - (glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS ? 1.0f : 0.0f);
        const float right = (glfwGetKey(window, GLFW_KEY_D) == GLFW_PRESS ? 1.0f : 0.0f)
                          - (glfwGetKey(window, GLFW_KEY_A) == GLFW_PRESS ? 1.0f : 0.0f);
        const bool sprint = (glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS);
        const bool space_down = (glfwGetKey(window, GLFW_KEY_SPACE) == GLFW_PRESS);
        const bool jump_pressed = space_down && !prev_space;
        prev_space = space_down;

        irige::runtime::RuntimeControlInput ctrl{};
        if (runtime->is_follow_camera_active()) {
            runtime->set_play_character_input(fwd, right, sprint, jump_pressed);
        } else {
            ctrl.allow_fly_camera = true;
            ctrl.fly_forward = fwd;
            ctrl.fly_right = right;
            ctrl.fly_up = (glfwGetKey(window, GLFW_KEY_E) == GLFW_PRESS ? 1.0f : 0.0f)
                        - (glfwGetKey(window, GLFW_KEY_Q) == GLFW_PRESS ? 1.0f : 0.0f);
            ctrl.fly_sprint = sprint;
        }

        runtime->step(timer, ctrl, nullptr);
        pipeline->pump_streaming_uploads(runtime.get(), 1u);

        int fb_w = 1;
        int fb_h = 1;
        glfwGetFramebufferSize(window, &fb_w, &fb_h);
        pipeline->render_backbuffer(*runtime, frame_arena, fb_w, fb_h, nullptr);
        glfwSwapBuffers(window);

        ++frame_num;
        if (opts.max_frames > 0 && frame_num >= opts.max_frames) {
            glfwSetWindowShouldClose(window, GLFW_TRUE);
        }
    }

    runtime->shutdown();
    runtime.reset();
    pipeline->shutdown();
    pipeline.reset();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
