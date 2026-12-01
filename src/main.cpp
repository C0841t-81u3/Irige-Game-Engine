#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>

#include "irige/c_api.h"
#include "core/arena.hpp"
#include "core/timer.hpp"
#include "rhi/renderer.hpp"
#include "scene/camera.hpp"
#include "world/terrain.hpp"

namespace {

struct InputState {
    irige::scene::Camera* camera{nullptr};
    double last_x{0.0};
    double last_y{0.0};
    bool first_mouse{true};
    bool cursor_locked{true};
    bool wireframe{false};
};

void on_mouse_move(GLFWwindow* win, double xpos, double ypos) {
    auto* state = static_cast<InputState*>(glfwGetWindowUserPointer(win));
    if (!state || !state->cursor_locked) return;
    if (state->first_mouse) {
        state->last_x = xpos;
        state->last_y = ypos;
        state->first_mouse = false;
        return;
    }
    const float dx = static_cast<float>(xpos - state->last_x);
    const float dy = static_cast<float>(ypos - state->last_y);
    state->last_x = xpos;
    state->last_y = ypos;
    state->camera->rotate(dx, dy);
}

void on_scroll(GLFWwindow* win, double /*xoffset*/, double yoffset) {
    auto* state = static_cast<InputState*>(glfwGetWindowUserPointer(win));
    if (state) state->camera->adjust_fov(static_cast<float>(yoffset));
}

std::string resolve_asset_path(const char* argv0, std::string_view relative_path) {
    namespace fs = std::filesystem;
    const fs::path rel(relative_path);
    if (fs::exists(rel)) {
        return rel.string();
    }
    if (argv0 && *argv0) {
        const fs::path exe_relative = fs::path(argv0).parent_path() / rel;
        if (fs::exists(exe_relative)) {
            return exe_relative.string();
        }
    }
    return rel.string();
}

irige::rhi::QualityPreset parse_quality_arg(int argc, char** argv) {
    using irige::rhi::QualityPreset;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string_view(argv[i]) == "--quality") {
            const std::string_view val(argv[i + 1]);
            if (val == "low") return QualityPreset::Low;
            if (val == "medium") return QualityPreset::Medium;
            if (val == "high") return QualityPreset::High;
            if (val == "ultra") return QualityPreset::Ultra;
        }
    }
    return QualityPreset::Medium;
}

irige::rhi::QualityPreset next_quality_preset(irige::rhi::QualityPreset current) noexcept {
    using irige::rhi::QualityPreset;
    switch (current) {
        case QualityPreset::Low:    return QualityPreset::Medium;
        case QualityPreset::Medium: return QualityPreset::High;
        case QualityPreset::High:   return QualityPreset::Ultra;
        case QualityPreset::Ultra:  return QualityPreset::Low;
    }
    return QualityPreset::Medium;
}

}  // namespace

int main(int argc, char** argv) {
    const IrigeEngineProbe probe = irige_core_probe();
    std::cout << "[Core] " << probe.engine_name
              << " v" << probe.version.major << "." << probe.version.minor << "." << probe.version.patch
              << " (ABI v" << probe.version.abi_version << ", " << probe.core_backend
              << ", " << probe.pointer_width_bits << "-bit "
              << (probe.is_debug_build ? "Debug" : "Release") << ")\n";

    if (!glfwInit()) {
        std::cerr << "[Engine] Failed to initialize GLFW\n";
        return 1;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    GLFWwindow* window = glfwCreateWindow(1280, 720, "Irige Game Engine | Stage 1", nullptr, nullptr);
    if (!window) {
        std::cerr << "[Engine] Failed to create OpenGL 4.5 window\n";
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);  // VSync enabled for smooth frame pacing

    auto renderer = irige::rhi::create_renderer(irige::rhi::BackendAPI::OpenGL45);
    if (!renderer) {
        glfwDestroyWindow(window);
        glfwTerminate();
        return 1;
    }

    irige::rhi::RendererInitDesc init_desc{};
    init_desc.backend = irige::rhi::BackendAPI::OpenGL45;
    init_desc.proc_loader = glfwGetProcAddress;
    init_desc.vert_shader_path = resolve_asset_path(argc > 0 ? argv[0] : nullptr, "shaders/pbr_terrain.vert");
    init_desc.frag_shader_path = resolve_asset_path(argc > 0 ? argv[0] : nullptr, "shaders/pbr_terrain.frag");

    if (!renderer->init(init_desc)) {
        glfwDestroyWindow(window);
        glfwTerminate();
        return 1;
    }

    const auto& dev = renderer->device_info();
    std::cout << "[RHI/OpenGL45] GPU: " << dev.renderer << " (" << dev.vendor << ")\n"
              << "[RHI/OpenGL45] OpenGL: " << dev.api_version << "\n";

    // 16 MB pre-allocated per-frame scratch arena (zero heap allocations inside main loop)
    irige::core::LinearArena frame_arena(16u * 1024u * 1024u);
    irige::core::FrameTimer timer(1.0 / 60.0);
    irige::scene::Camera camera;

    irige::rhi::QualityPreset quality = parse_quality_arg(argc, argv);
    irige::world::HighlandConfig terrain_cfg = irige::world::make_highland_config(quality);
    {
        const irige::world::TerrainMesh terrain = irige::world::generate_highland_terrain(terrain_cfg);
        renderer->upload_terrain(terrain.as_view());
        std::cout << "[World] Terrain quality=" << irige::rhi::quality_preset_name(quality)
                  << " (" << terrain_cfg.grid_size << "x" << terrain_cfg.grid_size << ", "
                  << renderer->triangle_count() << " tris, "
                  << (renderer->vram_bytes() / (1024.0 * 1024.0)) << " MB VRAM)\n";
    }

    InputState input{&camera};
    glfwSetWindowUserPointer(window, &input);
    glfwSetCursorPosCallback(window, on_mouse_move);
    glfwSetScrollCallback(window, on_scroll);
    glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);

    bool prev_f1 = false;
    bool prev_f2 = false;
    bool prev_tab = false;
    float sun_angle = 0.55f;
    double hud_timer = 0.0;

    while (!glfwWindowShouldClose(window)) {
        frame_arena.reset();
        const double dt = timer.tick();
        glfwPollEvents();

        if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS) {
            glfwSetWindowShouldClose(window, GLFW_TRUE);
        }

        // F1 toggles wireframe
        const bool f1 = glfwGetKey(window, GLFW_KEY_F1) == GLFW_PRESS;
        if (f1 && !prev_f1) {
            input.wireframe = !input.wireframe;
            renderer->set_wireframe(input.wireframe);
        }
        prev_f1 = f1;

        // F2 cycles terrain detail preset (scales from integrated GPUs to flagship hardware)
        const bool f2 = glfwGetKey(window, GLFW_KEY_F2) == GLFW_PRESS;
        if (f2 && !prev_f2) {
            quality = next_quality_preset(quality);
            terrain_cfg = irige::world::make_highland_config(quality, terrain_cfg.seed);
            const irige::world::TerrainMesh terrain = irige::world::generate_highland_terrain(terrain_cfg);
            renderer->upload_terrain(terrain.as_view());
        }
        prev_f2 = f2;

        // Tab releases/locks mouse cursor
        const bool tab = glfwGetKey(window, GLFW_KEY_TAB) == GLFW_PRESS;
        if (tab && !prev_tab) {
            input.cursor_locked = !input.cursor_locked;
            input.first_mouse = true;
            glfwSetInputMode(window, GLFW_CURSOR, input.cursor_locked ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
        }
        prev_tab = tab;

        // Fixed-timestep simulation updates (camera + sun azimuth)
        while (timer.consume_fixed_step()) {
            const float fdt = static_cast<float>(timer.fixed_dt());
            const float fwd = (glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS ? 1.0f : 0.0f)
                            - (glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS ? 1.0f : 0.0f);
            const float str = (glfwGetKey(window, GLFW_KEY_D) == GLFW_PRESS ? 1.0f : 0.0f)
                            - (glfwGetKey(window, GLFW_KEY_A) == GLFW_PRESS ? 1.0f : 0.0f);
            const float up  = (glfwGetKey(window, GLFW_KEY_E) == GLFW_PRESS ? 1.0f : 0.0f)
                            - (glfwGetKey(window, GLFW_KEY_Q) == GLFW_PRESS ? 1.0f : 0.0f);
            const bool sprint = glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS;

            camera.move(fwd, str, up, fdt, sprint);

            // Keep camera above terrain surface
            const float ground_y = irige::world::sample_highland_height(camera.position.x, camera.position.z, terrain_cfg);
            if (camera.position.y < ground_y + 2.2f) {
                camera.position.y = ground_y + 2.2f;
            }

            if (glfwGetKey(window, GLFW_KEY_LEFT) == GLFW_PRESS)  sun_angle -= 0.7f * fdt;
            if (glfwGetKey(window, GLFW_KEY_RIGHT) == GLFW_PRESS) sun_angle += 0.7f * fdt;
        }

        int fb_w = 1, fb_h = 1;
        glfwGetFramebufferSize(window, &fb_w, &fb_h);
        renderer->resize(fb_w, fb_h);
        renderer->begin_frame();

        // Allocate per-frame uniform packet from the LinearArena (zero malloc)
        auto frame_slot = frame_arena.alloc_array<irige::rhi::FrameUniforms>(1);
        auto& frame = frame_slot[0];
        const float aspect = static_cast<float>(fb_w) / static_cast<float>(fb_h > 0 ? fb_h : 1);
        frame.view_proj = camera.projection_matrix(aspect) * camera.view_matrix();
        frame.camera_pos = camera.position;
        frame.sun_dir = glm::normalize(glm::vec3{std::cos(sun_angle), 0.42f, std::sin(sun_angle)});
        frame.sun_color = glm::vec3{3.2f, 2.45f, 1.75f};
        frame.fog_density = 0.0042f;

        renderer->draw_terrain(frame);
        glfwSwapBuffers(window);

        hud_timer += dt;
        if (hud_timer >= 0.35) {
            hud_timer = 0.0;
            char title[192];
            std::snprintf(title, sizeof(title),
                "Irige Game Engine | %s | %.0f FPS (%.2f ms) | %u tris | Arena: %zu B",
                irige::rhi::quality_preset_name(quality),
                timer.smoothed_fps(), timer.smoothed_ms(),
                renderer->triangle_count(), frame_arena.used_bytes());
            glfwSetWindowTitle(window, title);
        }
    }

    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
