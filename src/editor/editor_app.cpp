#include "editor/editor_app.hpp"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#include "editor/theme.hpp"
#include "irige/c_api.h"
#include "world/terrain.hpp"

namespace irige::editor {

namespace {

constexpr float kToolbarHeight = 44.0f;
constexpr float kTwoPi = 6.28318530717958647692f;

void copy_cstr(char* dst, std::size_t cap, std::string_view src) noexcept {
    if (cap == 0) {
        return;
    }
    const std::size_t n = std::min(src.size(), cap - 1);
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

bool is_core_scene_node(const scene::Scene& scene, scene::NodeId id) noexcept {
    return id == scene.root_id() ||
           id == scene.camera_node_id() ||
           id == scene.sun_node_id() ||
           id == scene.terrain_node_id() ||
           id == scene.swarm_node_id();
}

const char* node_badge(scene::NodeType type) noexcept {
    switch (type) {
        case scene::NodeType::Root:             return "[Root]";
        case scene::NodeType::Camera:           return "[Cam]";
        case scene::NodeType::DirectionalLight: return "[Sun]";
        case scene::NodeType::Terrain:          return "[Mesh]";
        case scene::NodeType::EntitySwarm:      return "[Swarm]";
        case scene::NodeType::MeshInstance:     return "[GLTF]";
        case scene::NodeType::Empty:            return "[Node]";
    }
    return "[Node]";
}

float sample_scene_terrain_height(const scene::Scene& scene, float x, float z) noexcept {
    const auto& ts = scene.terrain();
    world::HighlandConfig cfg = world::make_highland_config(ts.quality, ts.seed);
    cfg.world_size = ts.world_size;
    cfg.max_height = ts.max_height;
    cfg.octaves = ts.octaves;
    return world::sample_highland_height(x, z, cfg);
}

std::string resolve_asset_file(
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& project_root,
    std::string_view raw_path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path direct(raw_path);
    if (fs::exists(direct, ec)) {
        return direct.string();
    }
    const fs::path p1 = exe_dir / direct;
    if (fs::exists(p1, ec)) {
        return p1.string();
    }
    const fs::path p2 = project_root / direct;
    if (fs::exists(p2, ec)) {
        return p2.string();
    }
    return direct.string();
}

void extract_frustum_planes(const glm::mat4& vp, float out_planes[24]) noexcept {
    const glm::vec4 row0{vp[0][0], vp[1][0], vp[2][0], vp[3][0]};
    const glm::vec4 row1{vp[0][1], vp[1][1], vp[2][1], vp[3][1]};
    const glm::vec4 row2{vp[0][2], vp[1][2], vp[2][2], vp[3][2]};
    const glm::vec4 row3{vp[0][3], vp[1][3], vp[2][3], vp[3][3]};

    const glm::vec4 raw[6] = {
        row3 + row0,  // Left
        row3 - row0,  // Right
        row3 + row1,  // Bottom
        row3 - row1,  // Top
        row3 + row2,  // Near
        row3 - row2,  // Far
    };

    for (int i = 0; i < 6; ++i) {
        const float len = glm::length(glm::vec3(raw[i]));
        const glm::vec4 norm = (len > 1e-6f) ? (raw[i] / len) : glm::vec4{0.0f, 1.0f, 0.0f, 0.0f};
        out_planes[i * 4 + 0] = norm.x;
        out_planes[i * 4 + 1] = norm.y;
        out_planes[i * 4 + 2] = norm.z;
        out_planes[i * 4 + 3] = norm.w;
    }
}

ImVec4 status_color(scripting::ScriptStatus status) noexcept {
    switch (status) {
        case scripting::ScriptStatus::Unloaded: return theme::kTextMuted;
        case scripting::ScriptStatus::Loaded:   return theme::kAccentBlueHover;
        case scripting::ScriptStatus::Running:  return theme::kSuccessGreen;
        case scripting::ScriptStatus::Paused:   return theme::kWarnAmber;
        case scripting::ScriptStatus::Error:    return theme::kErrorRed;
    }
    return theme::kTextMuted;
}

}  // namespace

EditorApp::~EditorApp() {
    shutdown();
}

bool EditorApp::init(
    GLFWwindow* window,
    rhi::IRenderer* renderer,
    rhi::QualityPreset initial_quality,
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& project_root,
    bool persist_layout) {
    window_ = window;
    renderer_ = renderer;
    exe_dir_ = exe_dir;
    project_root_ = project_root;
    browser_dir_ = project_root;

    if (!window_ || !renderer_) {
        return false;
    }

    scene_.reset_default(initial_quality);
    scene_.sync_to_camera(camera_);
    selected_node_id_ = scene_.terrain_node_id();

    if (!viewport_fbo_.create(960, 540)) {
        log_message(IRIGE_LOG_ERROR, "[RHI] Failed to create offscreen viewport FBO");
        return false;
    }

    regenerate_terrain();

    if (!mesh_library_.create()) {
        log_message(IRIGE_LOG_ERROR, "[RHI] Failed to create static mesh megabuffer");
        return false;
    }

    const std::string inst_vert = resolve_asset_file(exe_dir_, project_root_, "shaders/pbr_instanced.vert");
    const std::string inst_frag = resolve_asset_file(exe_dir_, project_root_, "shaders/pbr_instanced.frag");
    if (!instanced_pass_.init(inst_vert, inst_frag)) {
        log_message(IRIGE_LOG_ERROR, "[RHI] Failed to initialize GPU indirect instanced pass");
        return false;
    }

    const rhi::ShadowShaderPaths shadow_paths{
        resolve_asset_file(exe_dir_, project_root_, "shaders/shadow_terrain.vert"),
        resolve_asset_file(exe_dir_, project_root_, "shaders/shadow_terrain.frag"),
        resolve_asset_file(exe_dir_, project_root_, "shaders/shadow_instanced.vert"),
        resolve_asset_file(exe_dir_, project_root_, "shaders/shadow_instanced.frag"),
        resolve_asset_file(exe_dir_, project_root_, "shaders/shadow_mesh.vert"),
        resolve_asset_file(exe_dir_, project_root_, "shaders/shadow_mesh.frag"),
    };
    if (!shadow_pass_.init(shadow_paths, static_cast<int>(scene_.sun().shadow_resolution))) {
        log_message(IRIGE_LOG_ERROR, "[RHI] Failed to initialize directional shadow pass");
        return false;
    }

    const std::string mesh_vert = resolve_asset_file(exe_dir_, project_root_, "shaders/pbr_mesh.vert");
    const std::string mesh_frag = resolve_asset_file(exe_dir_, project_root_, "shaders/pbr_mesh.frag");
    if (!mesh_pass_.init(mesh_vert, mesh_frag)) {
        log_message(IRIGE_LOG_ERROR, "[RHI] Failed to initialize glTF PBR mesh pass");
        return false;
    }

    if (scene::SceneNode* pillar = scene_.find_node(scene_.sample_pillar_node_id())) {
        pillar->transform.position.y = sample_scene_terrain_height(
            scene_, pillar->transform.position.x, pillar->transform.position.z);
        assign_node_model(*pillar, pillar->asset_path);
    }

    ecs_world_ = irige_ecs_create(IRIGE_ECS_MAX_ENTITIES);
    ecs_play_snapshot_ = irige_ecs_create(IRIGE_ECS_MAX_ENTITIES);
    if (!ecs_world_ || !ecs_play_snapshot_) {
        log_message(IRIGE_LOG_ERROR, "[ECS] Failed to allocate Rust SoA ECS worlds");
        return false;
    }
    respawn_swarm();

    const IrigeEngineAPI engine_api{
        this,
        &EditorApp::api_log,
        &EditorApp::api_find_node,
        &EditorApp::api_get_node_transform,
        &EditorApp::api_set_node_transform,
        &EditorApp::api_get_sun_angle,
        &EditorApp::api_set_sun_angle,
        &EditorApp::api_get_entity_count,
        &EditorApp::api_spawn_swarm,
    };
    script_host_.init(engine_api, exe_dir_);
    attach_default_example_scripts();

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

    if (!ImGui_ImplGlfw_InitForOpenGL(window_, true)) {
        log_message(IRIGE_LOG_ERROR, "[Editor] ImGui_ImplGlfw_InitForOpenGL failed");
        ImGui::DestroyContext();
        return false;
    }
    if (!ImGui_ImplOpenGL3_Init("#version 450 core")) {
        log_message(IRIGE_LOG_ERROR, "[Editor] ImGui_ImplOpenGL3_Init failed");
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        return false;
    }
    imgui_initialized_ = true;

    refresh_asset_browser();

    const IrigeEngineProbe probe = irige_core_probe();
    const auto& dev = renderer_->device_info();
    char buf[256];
    std::snprintf(buf, sizeof(buf), "[Core] %s v%u.%u.%u (ABI v%u, %s)",
                  probe.engine_name, probe.version.major, probe.version.minor, probe.version.patch,
                  probe.version.abi_version, probe.core_backend);
    log_message(IRIGE_LOG_INFO, buf);
    std::snprintf(buf, sizeof(buf), "[RHI/OpenGL45] GPU: %s (%s)", dev.renderer.c_str(), dev.vendor.c_str());
    log_message(IRIGE_LOG_INFO, buf);
    log_message(IRIGE_LOG_INFO, "[Editor] Stage 4 workspace ready (PCF Directional Shadows + glTF 2.0 PBR Importer).");
    return true;
}

void EditorApp::shutdown() noexcept {
    if (sim_state_ != SimulationState::Stopped) {
        stop_play_mode();
    }
    script_host_.shutdown();
    for (auto& slot : model_cache_) {
        slot.model.destroy();
        slot.path[0] = '\0';
        slot.loaded = false;
    }
    mesh_pass_.shutdown();
    shadow_pass_.shutdown();
    instanced_pass_.shutdown();
    mesh_library_.destroy();
    viewport_fbo_.destroy();

    if (ecs_play_snapshot_) {
        irige_ecs_destroy(ecs_play_snapshot_);
        ecs_play_snapshot_ = nullptr;
    }
    if (ecs_world_) {
        irige_ecs_destroy(ecs_world_);
        ecs_world_ = nullptr;
    }

    if (imgui_initialized_) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        imgui_initialized_ = false;
    }
}

void EditorApp::attach_default_example_scripts() {
    if (script_host_.can_resolve("scripts/rust_day_cycle")) {
        if (scene::SceneNode* sun = scene_.find_node(scene_.sun_node_id())) {
            scene::Scene::set_node_script(*sun, "scripts/rust_day_cycle");
            script_host_.sync_node(sun->id, sun->script_path, sun->script_enabled, false, sun->active);
        }
    }
    if (script_host_.can_resolve("scripts/cpp_camera_bob")) {
        if (scene::SceneNode* cam = scene_.find_node(scene_.camera_node_id())) {
            scene::Scene::set_node_script(*cam, "scripts/cpp_camera_bob");
            script_host_.sync_node(cam->id, cam->script_path, cam->script_enabled, false, cam->active);
        }
    }
}

void EditorApp::log_message(IrigeLogLevel level, const char* msg) noexcept {
    if (msg) {
        console_.push(level, elapsed_time_, msg, true);
    }
}

void EditorApp::api_log(void* ctx, IrigeLogLevel level, const char* message) {
    if (auto* self = static_cast<EditorApp*>(ctx)) {
        self->log_message(level, message);
    }
}

IrigeNodeId EditorApp::api_find_node(void* ctx, const char* name) {
    auto* self = static_cast<EditorApp*>(ctx);
    if (!self || !name) {
        return scene::kInvalidNodeId;
    }
    if (const scene::SceneNode* node = self->scene_.find_node_by_name(name)) {
        return node->id;
    }
    return scene::kInvalidNodeId;
}

int EditorApp::api_get_node_transform(void* ctx, IrigeNodeId node_id, IrigeTransform* out_transform) {
    auto* self = static_cast<EditorApp*>(ctx);
    if (!self || !out_transform) {
        return 0;
    }
    if (node_id == self->scene_.camera_node_id()) {
        self->scene_.sync_from_camera(self->camera_);
    }
    const scene::SceneNode* node = self->scene_.find_node(node_id);
    if (!node) {
        return 0;
    }
    out_transform->position = {node->transform.position.x, node->transform.position.y, node->transform.position.z};
    out_transform->rotation_deg = {
        node->transform.rotation_deg.x,
        node->transform.rotation_deg.y,
        node->transform.rotation_deg.z,
    };
    out_transform->scale = {node->transform.scale.x, node->transform.scale.y, node->transform.scale.z};
    return 1;
}

int EditorApp::api_set_node_transform(void* ctx, IrigeNodeId node_id, const IrigeTransform* transform) {
    auto* self = static_cast<EditorApp*>(ctx);
    if (!self || !transform) {
        return 0;
    }
    scene::SceneNode* node = self->scene_.find_node(node_id);
    if (!node) {
        return 0;
    }
    node->transform.position = glm::vec3{transform->position.x, transform->position.y, transform->position.z};
    node->transform.rotation_deg = glm::vec3{transform->rotation_deg.x, transform->rotation_deg.y, transform->rotation_deg.z};
    node->transform.scale = glm::vec3{transform->scale.x, transform->scale.y, transform->scale.z};

    if (node_id == self->scene_.camera_node_id()) {
        self->scene_.sync_to_camera(self->camera_);
    } else if (node_id == self->scene_.sun_node_id()) {
        self->scene_.sync_to_sun_from_node();
    }
    return 1;
}

float EditorApp::api_get_sun_angle(void* ctx) {
    const auto* self = static_cast<const EditorApp*>(ctx);
    return self ? self->scene_.sun().azimuth_rad : 0.0f;
}

void EditorApp::api_set_sun_angle(void* ctx, float angle_radians) {
    auto* self = static_cast<EditorApp*>(ctx);
    if (!self || !std::isfinite(angle_radians)) {
        return;
    }
    float wrapped = std::fmod(angle_radians, kTwoPi);
    if (wrapped < 0.0f) {
        wrapped += kTwoPi;
    }
    self->scene_.sun().azimuth_rad = wrapped;
    self->scene_.sync_from_sun_to_node();
}

std::uint32_t EditorApp::api_get_entity_count(void* ctx) {
    const auto* self = static_cast<const EditorApp*>(ctx);
    return (self && self->ecs_world_) ? irige_ecs_count(self->ecs_world_) : 0u;
}

std::uint32_t EditorApp::api_spawn_swarm(void* ctx, std::uint32_t count) {
    auto* self = static_cast<EditorApp*>(ctx);
    if (!self || !self->ecs_world_) {
        return 0u;
    }
    self->scene_.swarm().entity_count = std::min(count, static_cast<std::uint32_t>(IRIGE_ECS_MAX_ENTITIES));
    self->respawn_swarm();
    return irige_ecs_count(self->ecs_world_);
}

void EditorApp::respawn_swarm() {
    if (!ecs_world_) {
        return;
    }
    const auto& ts = scene_.terrain();
    auto& sw = scene_.swarm();
    sw.entity_count = std::min(sw.entity_count, static_cast<std::uint32_t>(IRIGE_ECS_MAX_ENTITIES));

    const std::uint32_t spawned = irige_ecs_spawn_grid(
        ecs_world_,
        sw.entity_count,
        ts.world_size,
        ts.max_height,
        ts.seed,
        ts.octaves,
        sw.spawn_seed);
    last_total_entities_ = spawned;

    char msg[160];
    std::snprintf(msg, sizeof(msg), "[ECS] Spawned %u SoA entities across terrain (seed=%u)",
                  spawned, sw.spawn_seed);
    log_message(IRIGE_LOG_INFO, msg);
}

const assets::GpuMeshModel* EditorApp::cached_model(int cache_idx) const noexcept {
    if (cache_idx < 0 || static_cast<std::size_t>(cache_idx) >= kMaxModelAssets) {
        return nullptr;
    }
    const auto& slot = model_cache_[static_cast<std::size_t>(cache_idx)];
    return (slot.loaded && slot.model.is_valid()) ? &slot.model : nullptr;
}

bool EditorApp::assign_node_model(scene::SceneNode& node, std::string_view raw_path) {
    if (raw_path.empty()) {
        node.asset_path[0] = '\0';
        node.model_cache_idx = -1;
        return true;
    }

    scene::Scene::set_node_asset(node, raw_path);
    const std::string resolved = resolve_asset_file(exe_dir_, project_root_, raw_path);

    for (std::size_t i = 0; i < kMaxModelAssets; ++i) {
        if (model_cache_[i].loaded &&
            (std::string_view(model_cache_[i].path) == resolved ||
             std::string_view(model_cache_[i].path) == raw_path)) {
            node.model_cache_idx = static_cast<int>(i);
            return true;
        }
    }

    int free_idx = -1;
    for (std::size_t i = 0; i < kMaxModelAssets; ++i) {
        if (!model_cache_[i].loaded) {
            free_idx = static_cast<int>(i);
            break;
        }
    }
    if (free_idx < 0) {
        log_message(IRIGE_LOG_ERROR, "[Assets] Model cache limit (32) reached");
        return false;
    }

    auto& slot = model_cache_[static_cast<std::size_t>(free_idx)];
    std::string err;
    if (!assets::GltfImporter::load(resolved, slot.model, err)) {
        node.model_cache_idx = -1;
        char err_buf[384];
        std::snprintf(err_buf, sizeof(err_buf), "[Assets] Failed to import '%.*s': %s",
                      static_cast<int>(std::min<std::size_t>(raw_path.size(), 180)),
                      raw_path.data(),
                      err.c_str());
        log_message(IRIGE_LOG_ERROR, err_buf);
        return false;
    }

    copy_cstr(slot.path, sizeof(slot.path), resolved);
    slot.loaded = true;
    node.model_cache_idx = free_idx;

    char ok_buf[256];
    std::snprintf(ok_buf, sizeof(ok_buf),
                  "[Assets] Imported '%s' (%zu prims, %u tris, %zu textures, %.2f MB VRAM)",
                  std::filesystem::path(resolved).filename().string().c_str(),
                  slot.model.primitives.size(),
                  slot.model.total_triangles,
                  slot.model.textures.size(),
                  static_cast<double>(slot.model.total_vram_bytes) / (1024.0 * 1024.0));
    log_message(IRIGE_LOG_INFO, ok_buf);
    return true;
}

void EditorApp::spawn_or_assign_model_from_browser(std::string_view raw_path) {
    if (scene::SceneNode* sel = scene_.find_node(selected_node_id_);
        sel && sel->type == scene::NodeType::MeshInstance) {
        assign_node_model(*sel, raw_path);
        return;
    }

    const std::string stem = std::filesystem::path(raw_path).stem().string();
    char name_buf[64];
    std::snprintf(name_buf, sizeof(name_buf), "%.*s_%u",
                  static_cast<int>(std::min<std::size_t>(stem.size(), 44)),
                  stem.empty() ? "Mesh" : stem.c_str(),
                  added_node_counter_++);
    const scene::NodeId created = scene_.add_node(name_buf, scene::NodeType::MeshInstance, scene_.root_id());
    if (created == scene::kInvalidNodeId) {
        log_message(IRIGE_LOG_WARN, "[Scene] Maximum node capacity reached");
        return;
    }
    if (scene::SceneNode* node = scene_.find_node(created)) {
        glm::vec3 fwd = camera_.forward();
        fwd.y = 0.0f;
        if (glm::dot(fwd, fwd) > 1e-4f) {
            fwd = glm::normalize(fwd);
        } else {
            fwd = glm::vec3{0.0f, 0.0f, -1.0f};
        }
        const glm::vec3 spawn_xz = camera_.position + fwd * 22.0f;
        node->transform.position = glm::vec3{
            spawn_xz.x,
            sample_scene_terrain_height(scene_, spawn_xz.x, spawn_xz.z),
            spawn_xz.z,
        };
        node->transform.scale = glm::vec3{2.5f, 2.5f, 2.5f};
        assign_node_model(*node, raw_path);
        selected_node_id_ = created;
    }
}

void EditorApp::regenerate_terrain() {
    const auto& ts = scene_.terrain();
    world::HighlandConfig cfg = world::make_highland_config(ts.quality, ts.seed);
    cfg.world_size = ts.world_size;
    cfg.max_height = ts.max_height;
    cfg.octaves = ts.octaves;

    const world::TerrainMesh mesh = world::generate_highland_terrain(cfg);
    renderer_->upload_terrain(mesh.as_view());
    terrain_dirty_ = false;

    if (ecs_world_) {
        irige_ecs_step(ecs_world_, 0.0f, ts.world_size * 0.45f, 0.0f, ts.world_size, ts.max_height, ts.seed);
    }
    if (scene::SceneNode* pillar = scene_.find_node(scene_.sample_pillar_node_id())) {
        pillar->transform.position.y = sample_scene_terrain_height(
            scene_, pillar->transform.position.x, pillar->transform.position.z);
    }

    char msg[192];
    std::snprintf(msg, sizeof(msg),
                  "[World] Terrain %s (%ux%u, seed=%u, height=%.1f, %u tris, %.2f MB VRAM)",
                  rhi::quality_preset_name(ts.quality),
                  cfg.grid_size, cfg.grid_size, cfg.seed, cfg.max_height,
                  renderer_->triangle_count(),
                  static_cast<double>(renderer_->vram_bytes()) / (1024.0 * 1024.0));
    log_message(IRIGE_LOG_INFO, msg);
}

void EditorApp::refresh_asset_browser() {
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

void EditorApp::enter_play_mode() {
    if (sim_state_ == SimulationState::Playing) {
        return;
    }
    if (sim_state_ == SimulationState::Stopped) {
        scene_.sync_from_camera(camera_);
        play_snapshot_ = scene_.capture_snapshot(camera_);
        has_play_snapshot_ = true;
        if (ecs_world_ && ecs_play_snapshot_) {
            irige_ecs_copy(ecs_play_snapshot_, ecs_world_);
        }
        script_host_.start_all(scene_);
        sim_state_ = SimulationState::Playing;
        log_message(IRIGE_LOG_INFO, "[Simulation] Play started");
    } else if (sim_state_ == SimulationState::Paused) {
        script_host_.resume_all();
        sim_state_ = SimulationState::Playing;
        log_message(IRIGE_LOG_INFO, "[Simulation] Resumed");
    }
}

void EditorApp::toggle_pause_mode() {
    if (sim_state_ == SimulationState::Playing) {
        script_host_.pause_all();
        sim_state_ = SimulationState::Paused;
        log_message(IRIGE_LOG_INFO, "[Simulation] Paused");
    } else if (sim_state_ == SimulationState::Paused) {
        script_host_.resume_all();
        sim_state_ = SimulationState::Playing;
        log_message(IRIGE_LOG_INFO, "[Simulation] Resumed");
    }
}

void EditorApp::stop_play_mode() {
    if (sim_state_ == SimulationState::Stopped) {
        return;
    }
    script_host_.stop_all();
    if (has_play_snapshot_) {
        scene_.restore_snapshot(play_snapshot_, camera_);
        has_play_snapshot_ = false;
    }
    if (ecs_world_ && ecs_play_snapshot_) {
        irige_ecs_copy(ecs_world_, ecs_play_snapshot_);
        last_total_entities_ = irige_ecs_count(ecs_world_);
    }
    for (const auto& node : scene_.nodes()) {
        script_host_.set_node_active(node.id, node.active, false, false);
    }
    sim_state_ = SimulationState::Stopped;
    log_message(IRIGE_LOG_INFO, "[Simulation] Stopped and restored edit-mode state");
}

void EditorApp::reload_scripts() {
    const bool is_playing = (sim_state_ == SimulationState::Playing);
    const bool is_paused = (sim_state_ == SimulationState::Paused);
    script_host_.reload_all(scene_, is_playing, is_paused);
    refresh_asset_browser();
}

void EditorApp::set_wireframe(bool enabled) noexcept {
    wireframe_ = enabled;
    if (renderer_) {
        renderer_->set_wireframe(wireframe_);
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
    ImGui::DockBuilderDockWindow("Asset Browser", dock_bottom);
    ImGui::DockBuilderDockWindow("Output Console", dock_bottom);

    ImGui::DockBuilderFinish(root);
}

void EditorApp::draw_dockspace() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 dock_pos(vp->WorkPos.x, vp->WorkPos.y + kToolbarHeight);
    const ImVec2 dock_size(vp->WorkSize.x, std::max(1.0f, vp->WorkSize.y - kToolbarHeight));

    ImGui::SetNextWindowPos(dock_pos);
    ImGui::SetNextWindowSize(dock_size);
    ImGui::SetNextWindowViewport(vp->ID);

    ImGuiWindowFlags host_flags =
        ImGuiWindowFlags_NoDocking |
        ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoNavFocus;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::Begin("##IrigeDockspaceHost", nullptr, host_flags);
    ImGui::PopStyleVar(3);

    const ImGuiID dockspace_id = ImGui::GetID("IrigeEditorDockSpace");
    if (!layout_initialized_ && dock_size.x > 100.0f && dock_size.y > 100.0f) {
        layout_initialized_ = true;
        if (!ini_existed_on_startup_ || ImGui::DockBuilderGetNode(dockspace_id) == nullptr) {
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

    ImGuiWindowFlags tb_flags =
        ImGuiWindowFlags_NoDocking |
        ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoSavedSettings;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 7.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.094f, 0.110f, 0.137f, 1.0f));
    ImGui::Begin("##IrigeTopToolbar", nullptr, tb_flags);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);

    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(theme::kAccentBlueHover, "IRIGE");
    ImGui::SameLine(0.0f, 14.0f);

    // Play
    const bool is_playing = (sim_state_ == SimulationState::Playing);
    const bool is_paused = (sim_state_ == SimulationState::Paused);
    const bool is_stopped = (sim_state_ == SimulationState::Stopped);

    if (is_playing) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.48f, 0.30f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.56f, 0.36f, 1.0f));
    }
    if (ImGui::Button(is_playing ? "Playing" : "Play")) {
        enter_play_mode();
    }
    if (is_playing) {
        ImGui::PopStyleColor(2);
    }
    ImGui::SameLine();

    // Pause
    ImGui::BeginDisabled(is_stopped);
    if (is_paused) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.62f, 0.45f, 0.15f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.72f, 0.52f, 0.18f, 1.0f));
    }
    if (ImGui::Button(is_paused ? "Resume" : "Pause")) {
        toggle_pause_mode();
    }
    if (is_paused) {
        ImGui::PopStyleColor(2);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();

    // Stop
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

    if (wireframe_) {
        ImGui::PushStyleColor(ImGuiCol_Button, theme::kAccentBlueActive);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, theme::kAccentBlue);
    }
    if (ImGui::Button(wireframe_ ? "Wireframe" : "Shaded")) {
        set_wireframe(!wireframe_);
    }
    if (wireframe_) {
        ImGui::PopStyleColor(2);
    }

    // Live telemetry pill on the right (zero heap allocations)
    char pill_buf[192];
    std::snprintf(pill_buf, sizeof(pill_buf),
                  "%.0f FPS  |  %.2f ms  |  Draws: %u  |  %u / %u Entities  |  Arena: %zu B",
                  timer.smoothed_fps(),
                  timer.smoothed_ms(),
                  last_draw_calls_,
                  last_visible_entities_,
                  last_total_entities_,
                  frame_arena.used_bytes());

    const ImGuiStyle& style = ImGui::GetStyle();
    const float pill_w = ImGui::CalcTextSize(pill_buf).x + style.FramePadding.x * 2.0f;
    const float right_x = ImGui::GetWindowWidth() - pill_w - style.WindowPadding.x;
    if (right_x > ImGui::GetCursorPosX() + 12.0f) {
        ImGui::SameLine(right_x);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.137f, 0.165f, 0.212f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.137f, 0.165f, 0.212f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.137f, 0.165f, 0.212f, 1.0f));
        ImGui::Button(pill_buf);
        ImGui::PopStyleColor(3);
    }

    ImGui::End();
}

void EditorApp::draw_scene_tree_node(const scene::SceneNode& node) {
    bool has_children = false;
    for (const auto& candidate : scene_.nodes()) {
        if (candidate.parent_id == node.id) {
            has_children = true;
            break;
        }
    }

    ImGuiTreeNodeFlags flags =
        ImGuiTreeNodeFlags_OpenOnArrow |
        ImGuiTreeNodeFlags_SpanAvailWidth |
        ImGuiTreeNodeFlags_DefaultOpen;
    if (!has_children) {
        flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    }
    if (node.id == selected_node_id_) {
        flags |= ImGuiTreeNodeFlags_Selected;
    }

    char label[128];
    std::snprintf(label, sizeof(label), "%s  %s", node_badge(node.type), node.name);

    const bool dimmed = !node.active;
    if (dimmed) {
        ImGui::PushStyleColor(ImGuiCol_Text, theme::kTextMuted);
    }

    const bool open = ImGui::TreeNodeEx(
        reinterpret_cast<const void*>(static_cast<std::uintptr_t>(node.id)),
        flags,
        "%s",
        label);

    if (dimmed) {
        ImGui::PopStyleColor();
    }

    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
        selected_node_id_ = node.id;
    }

    if (has_children && open) {
        for (const auto& child : scene_.nodes()) {
            if (child.parent_id == node.id) {
                draw_scene_tree_node(child);
            }
        }
        ImGui::TreePop();
    }
}

void EditorApp::draw_scene_tree_panel() {
    ImGui::Begin("Scene Tree");

    if (ImGui::Button("+ Add Node")) {
        ImGui::OpenPopup("AddNodePopup");
    }

    if (ImGui::BeginPopup("AddNodePopup")) {
        const scene::NodeId parent = (selected_node_id_ != scene::kInvalidNodeId)
            ? selected_node_id_
            : scene_.root_id();

        auto create_with_type = [&](scene::NodeType type, const char* prefix) {
            char name_buf[64];
            std::snprintf(name_buf, sizeof(name_buf), "%s_%u", prefix, added_node_counter_++);
            const scene::NodeId created = scene_.add_node(name_buf, type, parent);
            if (created != scene::kInvalidNodeId) {
                selected_node_id_ = created;
                char log_buf[128];
                std::snprintf(log_buf, sizeof(log_buf), "[Scene] Added node '%s'", name_buf);
                log_message(IRIGE_LOG_INFO, log_buf);
            } else {
                log_message(IRIGE_LOG_WARN, "[Scene] Maximum node capacity reached");
            }
        };

        if (ImGui::MenuItem("Node3D (Empty)")) {
            create_with_type(scene::NodeType::Empty, "Node3D");
        }
        if (ImGui::MenuItem("Camera3D")) {
            create_with_type(scene::NodeType::Camera, "Camera");
        }
        if (ImGui::MenuItem("DirectionalLight")) {
            create_with_type(scene::NodeType::DirectionalLight, "Light");
        }
        if (ImGui::MenuItem("MeshInstance (glTF)")) {
            create_with_type(scene::NodeType::MeshInstance, "Mesh");
            if (scene::SceneNode* added = scene_.find_node(selected_node_id_)) {
                glm::vec3 fwd = camera_.forward();
                fwd.y = 0.0f;
                if (glm::dot(fwd, fwd) > 1e-4f) {
                    fwd = glm::normalize(fwd);
                } else {
                    fwd = glm::vec3{0.0f, 0.0f, -1.0f};
                }
                const glm::vec3 pos_xz = camera_.position + fwd * 22.0f;
                added->transform.position = glm::vec3{
                    pos_xz.x,
                    sample_scene_terrain_height(scene_, pos_xz.x, pos_xz.z),
                    pos_xz.z,
                };
            }
        }
        ImGui::EndPopup();
    }

    const bool can_remove = !is_core_scene_node(scene_, selected_node_id_) &&
                            selected_node_id_ != scene::kInvalidNodeId;
    ImGui::SameLine();
    ImGui::BeginDisabled(!can_remove);
    if (ImGui::Button("Remove")) {
        if (scene_.remove_node(selected_node_id_)) {
            script_host_.prune_missing_nodes(scene_);
            selected_node_id_ = scene_.root_id();
        }
    }
    ImGui::EndDisabled();

    ImGui::Separator();

    ImGui::BeginChild("##SceneTreeList", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
    if (const scene::SceneNode* root = scene_.find_node(scene_.root_id())) {
        draw_scene_tree_node(*root);
    }
    ImGui::EndChild();

    ImGui::End();
}

void EditorApp::draw_inspector_panel() {
    ImGui::Begin("Inspector");

    scene::SceneNode* node = scene_.find_node(selected_node_id_);
    if (!node) {
        ImGui::TextColored(theme::kTextMuted, "Select a node in the Scene Tree.");
        ImGui::End();
        return;
    }

    if (node->id == scene_.camera_node_id()) {
        scene_.sync_from_camera(camera_);
    }

    const bool is_playing = (sim_state_ == SimulationState::Playing);
    const bool is_paused = (sim_state_ == SimulationState::Paused);
    const bool is_sim_active = is_playing || is_paused;

    ImGui::TextColored(theme::kAccentBlueHover, "%s", scene::node_type_label(node->type));
    ImGui::SameLine();
    if (ImGui::Checkbox("Active", &node->active)) {
        script_host_.set_node_active(node->id, node->active, is_playing, is_paused);
    }

    if (is_core_scene_node(scene_, node->id)) {
        ImGui::Text("Name: %s", node->name);
    } else {
        ImGui::InputText("Name", node->name, sizeof(node->name));
    }

    ImGui::Separator();

    if (ImGui::CollapsingHeader("Transform", ImGuiTreeNodeFlags_DefaultOpen)) {
        bool xform_changed = false;
        xform_changed |= ImGui::DragFloat3("Position", &node->transform.position.x, 0.25f);
        xform_changed |= ImGui::DragFloat3("Rotation", &node->transform.rotation_deg.x, 0.5f);
        xform_changed |= ImGui::DragFloat3("Scale", &node->transform.scale.x, 0.05f, 0.01f, 100.0f);

        if (xform_changed) {
            if (node->id == scene_.camera_node_id()) {
                scene_.sync_to_camera(camera_);
            } else if (node->id == scene_.sun_node_id()) {
                scene_.sync_to_sun_from_node();
            }
        }
    }

    if (node->id == scene_.camera_node_id()) {
        if (ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::SliderFloat("FOV (deg)", &camera_.fov_deg, 25.0f, 90.0f, "%.1f");
            ImGui::SliderFloat("Fly Speed", &camera_.move_speed, 5.0f, 120.0f, "%.1f");
            ImGui::Checkbox("Clamp Above Terrain", &camera_.clamp_to_terrain);
        }
    }

    if (node->id == scene_.sun_node_id()) {
        if (ImGui::CollapsingHeader("Sun & Atmosphere", ImGuiTreeNodeFlags_DefaultOpen)) {
            auto& sun = scene_.sun();
            float azimuth_deg = glm::degrees(sun.azimuth_rad);
            if (ImGui::SliderFloat("Sun Azimuth", &azimuth_deg, 0.0f, 360.0f, "%.1f deg")) {
                sun.azimuth_rad = glm::radians(azimuth_deg);
                node->transform.rotation_deg.y = azimuth_deg;
            }
            if (ImGui::SliderFloat("Sun Elevation", &sun.elevation_deg, 2.0f, 88.0f, "%.1f deg")) {
                node->transform.rotation_deg.x = -sun.elevation_deg;
            }
            ImGui::SliderFloat("Sun Intensity", &sun.intensity, 0.0f, 10.0f, "%.2f");
            ImGui::ColorEdit3("Sun Color", &sun.color.x);
            ImGui::SliderFloat("Fog Density", &sun.fog_density, 0.0f, 0.02f, "%.5f");
        }
        if (ImGui::CollapsingHeader("Shadow Settings", ImGuiTreeNodeFlags_DefaultOpen)) {
            auto& sun = scene_.sun();
            ImGui::Checkbox("Cast Shadows", &sun.cast_shadows);
            static const char* kResLabels[] = {"1024 x 1024", "2048 x 2048", "4096 x 4096"};
            static constexpr std::uint32_t kResValues[] = {1024u, 2048u, 4096u};
            int res_idx = (sun.shadow_resolution <= 1024u) ? 0 : (sun.shadow_resolution <= 2048u ? 1 : 2);
            if (ImGui::Combo("Resolution", &res_idx, kResLabels, 3)) {
                sun.shadow_resolution = kResValues[res_idx];
                shadow_pass_.resize(static_cast<int>(sun.shadow_resolution));
            }
            ImGui::SliderFloat("Shadow Radius", &sun.shadow_radius, 30.0f, 300.0f, "%.0f m");
            ImGui::SliderFloat("Bias", &sun.shadow_bias, 0.0001f, 0.0100f, "%.5f");
            ImGui::TextColored(
                theme::kTextMuted,
                "Shadow Map: %dx%d  |  VRAM: %.2f MB",
                shadow_pass_.resolution(),
                shadow_pass_.resolution(),
                static_cast<double>(shadow_pass_.vram_bytes()) / (1024.0 * 1024.0));
        }
    }

    if (node->id == scene_.terrain_node_id()) {
        if (ImGui::CollapsingHeader("Terrain Generator", ImGuiTreeNodeFlags_DefaultOpen)) {
            auto& ts = scene_.terrain();
            static const char* kQualityItems[] = {
                "Low (128x128)",
                "Medium (256x256)",
                "High (512x512)",
                "Ultra (768x768)",
            };
            int quality_idx = static_cast<int>(ts.quality);
            if (ImGui::Combo("Quality", &quality_idx, kQualityItems, 4)) {
                ts.quality = static_cast<rhi::QualityPreset>(quality_idx);
            }
            ImGui::DragFloat("World Size", &ts.world_size, 2.0f, 64.0f, 1024.0f, "%.0f m");
            ImGui::SliderFloat("Max Height", &ts.max_height, 4.0f, 140.0f, "%.1f m");

            const std::uint32_t seed_step = 1u;
            ImGui::InputScalar("Seed", ImGuiDataType_U32, &ts.seed, &seed_step);
            int octaves_i = static_cast<int>(ts.octaves);
            if (ImGui::SliderInt("Octaves", &octaves_i, 1, 8)) {
                ts.octaves = static_cast<std::uint32_t>(octaves_i);
            }

            if (ImGui::Button("Regenerate", ImVec2(-FLT_MIN, 0.0f))) {
                terrain_dirty_ = true;
            }

            ImGui::TextColored(
                theme::kTextMuted,
                "Triangles: %u  |  Mesh VRAM: %.2f MB",
                renderer_->triangle_count(),
                static_cast<double>(renderer_->vram_bytes()) / (1024.0 * 1024.0));
        }
    }

    if (node->id == scene_.swarm_node_id()) {
        if (ImGui::CollapsingHeader("Entity Swarm (Rust SoA ECS)", ImGuiTreeNodeFlags_DefaultOpen)) {
            auto& sw = scene_.swarm();
            int count_i = static_cast<int>(sw.entity_count);
            if (ImGui::SliderInt("Entity Count", &count_i, 0, static_cast<int>(IRIGE_ECS_MAX_ENTITIES))) {
                sw.entity_count = static_cast<std::uint32_t>(std::max(0, count_i));
                respawn_swarm();
            }

            if (ImGui::Button("1K")) {
                sw.entity_count = 1000u;
                respawn_swarm();
            }
            ImGui::SameLine();
            if (ImGui::Button("5K")) {
                sw.entity_count = 5000u;
                respawn_swarm();
            }
            ImGui::SameLine();
            if (ImGui::Button("10K")) {
                sw.entity_count = 10000u;
                respawn_swarm();
            }
            ImGui::SameLine();
            if (ImGui::Button("Respawn")) {
                respawn_swarm();
            }

            ImGui::Checkbox("Frustum Culling", &sw.frustum_culling);
            ImGui::SliderFloat("Simulation Speed", &sw.sim_speed, 0.0f, 3.0f, "%.2fx");

            ImGui::TextColored(
                theme::kTextMuted,
                "Visible: %u / %u  |  Draws: %u  |  GPU SSBO: %.2f MB",
                last_visible_entities_,
                last_total_entities_,
                last_draw_calls_,
                static_cast<double>(instanced_pass_.vram_bytes() + mesh_library_.vram_bytes()) / (1024.0 * 1024.0));
        }
    }

    if (node->type == scene::NodeType::MeshInstance) {
        if (ImGui::CollapsingHeader("Mesh Instance (glTF 2.0 / PBR)", ImGuiTreeNodeFlags_DefaultOpen)) {
            const bool enter_model = ImGui::InputTextWithHint(
                "Model Path",
                "assets/models/sample_pillar.glb",
                node->asset_path,
                sizeof(node->asset_path),
                ImGuiInputTextFlags_EnterReturnsTrue);

            if (enter_model || ImGui::Button("Load / Apply Model")) {
                assign_node_model(*node, node->asset_path);
            }
            ImGui::SameLine();
            if (ImGui::Button("Clear Model")) {
                assign_node_model(*node, "");
            }

            ImGui::ColorEdit3("Albedo Tint", &node->albedo_tint.x);
            ImGui::SliderFloat("Metallic Scale", &node->metallic_scale, 0.0f, 2.0f, "%.2f");
            ImGui::SliderFloat("Roughness Scale", &node->roughness_scale, 0.05f, 2.0f, "%.2f");
            ImGui::Checkbox("Cast Shadows", &node->cast_shadows);

            if (const assets::GpuMeshModel* model = cached_model(node->model_cache_idx)) {
                ImGui::TextColored(
                    theme::kTextMuted,
                    "Prims: %zu  |  Tris: %u  |  Textures: %zu  |  VRAM: %.2f MB",
                    model->primitives.size(),
                    model->total_triangles,
                    model->textures.size(),
                    static_cast<double>(model->total_vram_bytes) / (1024.0 * 1024.0));
            } else {
                ImGui::TextColored(theme::kWarnAmber, "No valid glTF model loaded.");
            }
        }
    }

    if (ImGui::CollapsingHeader("Native Script", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (ImGui::Checkbox("Script Enabled", &node->script_enabled)) {
            script_host_.sync_node(node->id, node->script_path, node->script_enabled,
                                   is_sim_active && node->active, node->active);
            if (is_paused) {
                script_host_.pause_all();
            }
        }

        const bool enter_pressed = ImGui::InputTextWithHint(
            "Library Path",
            "scripts/rust_day_cycle",
            node->script_path,
            sizeof(node->script_path),
            ImGuiInputTextFlags_EnterReturnsTrue);

        if (enter_pressed || ImGui::Button("Load / Apply")) {
            script_host_.sync_node(node->id, node->script_path, node->script_enabled,
                                   is_sim_active && node->active, node->active);
            if (is_paused) {
                script_host_.pause_all();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Detach")) {
            node->script_path[0] = '\0';
            script_host_.unload_node(node->id);
        }

        const auto slot = script_host_.query_slot(node->id);
        ImGui::Text("Status:");
        ImGui::SameLine();
        ImGui::TextColored(status_color(slot.status), "%s", scripting::script_status_label(slot.status));
        if (!slot.detail.empty()) {
            ImGui::TextWrapped("%.*s", static_cast<int>(slot.detail.size()), slot.detail.data());
        }
    }

    ImGui::End();
}

void EditorApp::step_simulation(core::FrameTimer& timer, bool allow_camera_controls) {
    while (timer.consume_fixed_step()) {
        const float fdt = static_cast<float>(timer.fixed_dt());

        if (allow_camera_controls) {
            const float fwd = (glfwGetKey(window_, GLFW_KEY_W) == GLFW_PRESS ? 1.0f : 0.0f)
                            - (glfwGetKey(window_, GLFW_KEY_S) == GLFW_PRESS ? 1.0f : 0.0f);
            const float str = (glfwGetKey(window_, GLFW_KEY_D) == GLFW_PRESS ? 1.0f : 0.0f)
                            - (glfwGetKey(window_, GLFW_KEY_A) == GLFW_PRESS ? 1.0f : 0.0f);
            const float up  = (glfwGetKey(window_, GLFW_KEY_E) == GLFW_PRESS ? 1.0f : 0.0f)
                            - (glfwGetKey(window_, GLFW_KEY_Q) == GLFW_PRESS ? 1.0f : 0.0f);
            const bool sprint = (glfwGetKey(window_, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS);

            const bool moving = (fwd != 0.0f || str != 0.0f || up != 0.0f);
            camera_.move(fwd, str, up, fdt, sprint);

            if (moving && camera_.clamp_to_terrain) {
                const float ground_y = sample_scene_terrain_height(scene_, camera_.position.x, camera_.position.z);
                if (camera_.position.y < ground_y + 2.2f) {
                    camera_.position.y = ground_y + 2.2f;
                }
            }
            if (moving) {
                scene_.sync_from_camera(camera_);
            }

            if (glfwGetKey(window_, GLFW_KEY_LEFT) == GLFW_PRESS) {
                api_set_sun_angle(this, scene_.sun().azimuth_rad - 0.7f * fdt);
            }
            if (glfwGetKey(window_, GLFW_KEY_RIGHT) == GLFW_PRESS) {
                api_set_sun_angle(this, scene_.sun().azimuth_rad + 0.7f * fdt);
            }
        }

        if (sim_state_ == SimulationState::Playing) {
            const scene::SceneNode* swarm_node = scene_.find_node(scene_.swarm_node_id());
            const bool swarm_active = !swarm_node || swarm_node->active;
            if (swarm_active && ecs_world_) {
                const auto& ts = scene_.terrain();
                const auto& sw = scene_.swarm();
                irige_ecs_step(
                    ecs_world_,
                    fdt,
                    ts.world_size * 0.45f,
                    sw.sim_speed,
                    ts.world_size,
                    ts.max_height,
                    ts.seed);
            }
            script_host_.update_all(fdt);
        }
    }
}

void EditorApp::draw_viewport_panel_and_render(core::LinearArena& frame_arena, core::FrameTimer& timer) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    const bool vp_open = ImGui::Begin("3D Viewport");
    ImGui::PopStyleVar();

    if (!vp_open) {
        viewport_looking_ = false;
        last_draw_calls_ = 0u;
        last_visible_entities_ = 0u;
        last_total_entities_ = ecs_world_ ? irige_ecs_count(ecs_world_) : 0u;
        step_simulation(timer, false);
        ImGui::End();
        return;
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 img_size(std::max(1.0f, avail.x), std::max(1.0f, avail.y));
    const ImVec2 canvas_min = ImGui::GetCursorScreenPos();
    const ImVec2 canvas_max(canvas_min.x + img_size.x, canvas_min.y + img_size.y);

    const ImGuiIO& io = ImGui::GetIO();
    const int target_w = std::max(1, static_cast<int>(avail.x * io.DisplayFramebufferScale.x + 0.5f));
    const int target_h = std::max(1, static_cast<int>(avail.y * io.DisplayFramebufferScale.y + 0.5f));
    viewport_fbo_.resize(target_w, target_h);

    const bool vp_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    const bool vp_hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows);
    const bool canvas_hovered = vp_hovered && ImGui::IsMouseHoveringRect(canvas_min, canvas_max);

    if (canvas_hovered && !ImGui::IsAnyItemActive() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        viewport_looking_ = true;
        ImGui::SetWindowFocus();
    }
    if (viewport_looking_ && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
        viewport_looking_ = false;
    }

    if (viewport_looking_) {
        const ImVec2 delta = io.MouseDelta;
        if (delta.x != 0.0f || delta.y != 0.0f) {
            camera_.rotate(delta.x, delta.y);
            scene_.sync_from_camera(camera_);
        }
    }

    if (canvas_hovered && !io.WantTextInput && io.MouseWheel != 0.0f) {
        camera_.adjust_fov(io.MouseWheel);
    }

    const bool allow_camera_controls =
        (viewport_looking_ || (canvas_hovered && vp_focused)) &&
        !io.WantTextInput &&
        !ImGui::IsAnyItemActive();

    step_simulation(timer, allow_camera_controls);

    // Render directional shadow pass + PBR terrain + indirect ECS swarm + glTF PBR meshes (zero per-frame heap allocs)
    auto frame_slot = frame_arena.alloc_array<rhi::FrameUniforms>(1);
    if (!frame_slot.empty()) {
        auto& frame = frame_slot[0];
        const float aspect = static_cast<float>(viewport_fbo_.width()) /
                             static_cast<float>(std::max(1, viewport_fbo_.height()));
        frame.view_proj = camera_.projection_matrix(aspect) * camera_.view_matrix();
        const scene::SceneNode* terrain_node = scene_.find_node(scene_.terrain_node_id());
        const bool terrain_active = !terrain_node || terrain_node->active;
        frame.model = terrain_active ? scene_.world_matrix(scene_.terrain_node_id()) : glm::mat4(1.0f);
        frame.camera_pos = camera_.position;
        const auto& sun_cfg = scene_.sun();
        frame.sun_dir = sun_cfg.direction();
        const scene::SceneNode* sun_node = scene_.find_node(scene_.sun_node_id());
        const bool sun_active = !sun_node || sun_node->active;
        frame.sun_color = sun_active ? sun_cfg.hdr_radiance() : glm::vec3(0.0f);
        frame.fog_density = sun_cfg.fog_density;

        const scene::SceneNode* swarm_node = scene_.find_node(scene_.swarm_node_id());
        const bool swarm_active = !swarm_node || swarm_node->active;
        const std::uint32_t total_entities = ecs_world_ ? irige_ecs_count(ecs_world_) : 0u;
        std::uint32_t visible_entities = 0u;
        std::uint32_t draw_calls = 0u;

        // 1. Directional Shadow Map Pass (texel-snapped orthographic projection)
        if (shadow_pass_.is_valid()) {
            shadow_pass_.resize(static_cast<int>(sun_cfg.shadow_resolution));

            glm::vec3 cam_fwd_xz{camera_.forward().x, 0.0f, camera_.forward().z};
            if (glm::dot(cam_fwd_xz, cam_fwd_xz) > 1e-4f) {
                cam_fwd_xz = glm::normalize(cam_fwd_xz);
            } else {
                cam_fwd_xz = glm::vec3{0.0f, 0.0f, -1.0f};
            }
            const glm::vec3 shadow_focus = camera_.position + cam_fwd_xz * (sun_cfg.shadow_radius * 0.45f);
            frame.light_view_proj = shadow_pass_.compute_light_view_proj(
                frame.sun_dir, shadow_focus, sun_cfg.shadow_radius);
            frame.shadow_map_texture = shadow_pass_.depth_texture();
            frame.shadow_enabled = (sun_active && sun_cfg.cast_shadows) ? 1.0f : 0.0f;
            frame.shadow_bias = sun_cfg.shadow_bias;

            if (sun_active && sun_cfg.cast_shadows) {
                std::span<IrigeInstanceData> shadow_inst_staging;
                std::span<rhi::DrawElementsIndirectCommand> shadow_cmds;
                std::array<IrigeDrawBucket, rhi::InstancedPass::kMeshBuckets> shadow_buckets{};
                std::uint32_t shadow_vis = 0u;

                if (swarm_active && total_entities > 0 && instanced_pass_.is_valid() && mesh_library_.is_valid()) {
                    shadow_inst_staging = frame_arena.alloc_array<IrigeInstanceData>(total_entities);
                    shadow_cmds = frame_arena.alloc_array<rhi::DrawElementsIndirectCommand>(
                        rhi::InstancedPass::kMeshBuckets);
                    if (!shadow_inst_staging.empty() && !shadow_cmds.empty()) {
                        float light_planes[24]{};
                        extract_frustum_planes(frame.light_view_proj, light_planes);
                        shadow_vis = irige_ecs_cull_and_pack(
                            ecs_world_,
                            light_planes,
                            1u,
                            shadow_inst_staging.data(),
                            static_cast<std::uint32_t>(shadow_inst_staging.size()),
                            shadow_buckets.data(),
                            static_cast<std::uint32_t>(shadow_buckets.size()));
                    }
                }

                shadow_pass_.begin(frame.light_view_proj);
                if (terrain_active) {
                    shadow_pass_.draw_terrain(*renderer_, frame.model);
                    ++draw_calls;
                }
                if (shadow_vis > 0 && !shadow_inst_staging.empty() && !shadow_cmds.empty()) {
                    draw_calls += shadow_pass_.draw_instanced(
                        instanced_pass_,
                        mesh_library_,
                        std::span<const IrigeInstanceData>{shadow_inst_staging.data(), shadow_vis},
                        shadow_buckets,
                        shadow_cmds);
                }
                for (const auto& node : scene_.nodes()) {
                    if (!node.active || node.type != scene::NodeType::MeshInstance || !node.cast_shadows) {
                        continue;
                    }
                    if (const assets::GpuMeshModel* model = cached_model(node.model_cache_idx)) {
                        draw_calls += shadow_pass_.draw_model(*model, scene_.world_matrix(node.id));
                    }
                }
                shadow_pass_.end();
            }
        }

        // 2. Main Camera Frustum Cull & Pack for 10K Instanced Entities
        std::span<IrigeInstanceData> inst_staging;
        std::span<rhi::DrawElementsIndirectCommand> cmd_staging;
        std::array<IrigeDrawBucket, rhi::InstancedPass::kMeshBuckets> buckets{};

        if (swarm_active && total_entities > 0 && instanced_pass_.is_valid() && mesh_library_.is_valid()) {
            inst_staging = frame_arena.alloc_array<IrigeInstanceData>(total_entities);
            cmd_staging = frame_arena.alloc_array<rhi::DrawElementsIndirectCommand>(rhi::InstancedPass::kMeshBuckets);
            if (!inst_staging.empty() && !cmd_staging.empty()) {
                float frustum_planes[24]{};
                extract_frustum_planes(frame.view_proj, frustum_planes);
                visible_entities = irige_ecs_cull_and_pack(
                    ecs_world_,
                    frustum_planes,
                    scene_.swarm().frustum_culling ? 1u : 0u,
                    inst_staging.data(),
                    static_cast<std::uint32_t>(inst_staging.size()),
                    buckets.data(),
                    static_cast<std::uint32_t>(buckets.size()));
            }
        }

        // 3. Color PBR Render Pass into Offscreen Viewport FBO
        viewport_fbo_.bind();
        renderer_->resize(viewport_fbo_.width(), viewport_fbo_.height());
        renderer_->begin_frame();
        if (terrain_active) {
            renderer_->draw_terrain(frame);
            ++draw_calls;
        }
        if (visible_entities > 0 && !inst_staging.empty() && !cmd_staging.empty()) {
            draw_calls += instanced_pass_.render(
                frame,
                mesh_library_,
                std::span<const IrigeInstanceData>{inst_staging.data(), visible_entities},
                buckets,
                cmd_staging);
        }
        if (mesh_pass_.is_valid()) {
            for (const auto& node : scene_.nodes()) {
                if (!node.active || node.type != scene::NodeType::MeshInstance) {
                    continue;
                }
                if (const assets::GpuMeshModel* model = cached_model(node.model_cache_idx)) {
                    draw_calls += mesh_pass_.draw_model(
                        frame,
                        *model,
                        scene_.world_matrix(node.id),
                        node.albedo_tint,
                        node.metallic_scale,
                        node.roughness_scale);
                }
            }
        }
        viewport_fbo_.unbind();

        last_draw_calls_ = draw_calls;
        last_visible_entities_ = visible_entities;
        last_total_entities_ = total_entities;
    }

    if (viewport_fbo_.is_valid()) {
        ImGui::Image(
            ImTextureRef(static_cast<ImTextureID>(viewport_fbo_.display_texture())),
            img_size,
            ImVec2(0.0f, 1.0f),
            ImVec2(1.0f, 0.0f));
    }

    // Subtle navigation overlay hint
    const ImVec2 rect_min = viewport_fbo_.is_valid() ? ImGui::GetItemRectMin() : canvas_min;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const char* hint = viewport_looking_
        ? "Looking (RMB)  |  WASD / Q / E Fly  |  Shift: Sprint"
        : "RMB + Drag: Look  |  WASD / Q / E: Fly  |  Scroll: FOV";
    const ImVec2 text_sz = ImGui::CalcTextSize(hint);
    const ImVec2 badge_min(rect_min.x + 10.0f, rect_min.y + 10.0f);
    const ImVec2 badge_max(badge_min.x + text_sz.x + 16.0f, badge_min.y + text_sz.y + 10.0f);
    dl->AddRectFilled(badge_min, badge_max, IM_COL32(18, 22, 28, 175), 4.0f);
    dl->AddText(ImVec2(badge_min.x + 8.0f, badge_min.y + 5.0f), IM_COL32(218, 226, 238, 230), hint);

    ImGui::End();
}

void EditorApp::draw_asset_browser_panel() {
    ImGui::Begin("Asset Browser");

    if (ImGui::Button("..")) {
        if (browser_dir_.has_parent_path() && browser_dir_ != browser_dir_.root_path()) {
            browser_dir_ = browser_dir_.parent_path();
            refresh_asset_browser();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Project")) {
        browser_dir_ = project_root_;
        refresh_asset_browser();
    }
    ImGui::SameLine();
    if (ImGui::Button("Scripts")) {
        const std::filesystem::path scripts_dir = exe_dir_ / "scripts";
        std::error_code ec;
        browser_dir_ = std::filesystem::exists(scripts_dir, ec) ? scripts_dir : (project_root_ / "examples" / "scripts");
        refresh_asset_browser();
    }
    ImGui::SameLine();
    if (ImGui::Button("Models")) {
        const std::filesystem::path models_dir = project_root_ / "assets" / "models";
        const std::filesystem::path exe_models = exe_dir_ / "assets" / "models";
        std::error_code ec;
        browser_dir_ = std::filesystem::exists(models_dir, ec) ? models_dir : exe_models;
        refresh_asset_browser();
    }
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) {
        refresh_asset_browser();
    }
    ImGui::SameLine();

    const bool has_valid_sel =
        selected_browser_index_ >= 0 &&
        static_cast<std::size_t>(selected_browser_index_) < browser_entries_.size();
    const bool has_selected_lib =
        has_valid_sel && browser_entries_[static_cast<std::size_t>(selected_browser_index_)].is_script_library;
    const bool has_selected_model =
        has_valid_sel && browser_entries_[static_cast<std::size_t>(selected_browser_index_)].is_model_asset;

    ImGui::BeginDisabled(!has_selected_lib || selected_node_id_ == scene::kInvalidNodeId);
    if (ImGui::Button("Attach Script")) {
        const auto& entry = browser_entries_[static_cast<std::size_t>(selected_browser_index_)];
        if (scene::SceneNode* target = scene_.find_node(selected_node_id_)) {
            scene::Scene::set_node_script(*target, entry.full_path);
            const bool is_sim_active = (sim_state_ == SimulationState::Playing || sim_state_ == SimulationState::Paused);
            script_host_.sync_node(target->id, target->script_path, target->script_enabled,
                                   is_sim_active && target->active, target->active);
            if (sim_state_ == SimulationState::Paused) {
                script_host_.pause_all();
            }
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!has_selected_model);
    if (ImGui::Button("Spawn / Assign Model")) {
        const auto& entry = browser_entries_[static_cast<std::size_t>(selected_browser_index_)];
        spawn_or_assign_model_from_browser(entry.full_path);
    }
    ImGui::EndDisabled();

    ImGui::TextColored(theme::kTextMuted, "Path: %s", browser_dir_display_);
    ImGui::Separator();

    ImGui::BeginChild("##AssetBrowserList", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
    if (browser_entries_.empty()) {
        ImGui::TextColored(theme::kTextMuted, "(empty directory)");
    }
    for (std::size_t i = 0; i < browser_entries_.size(); ++i) {
        const auto& entry = browser_entries_[i];
        const bool is_sel = (static_cast<int>(i) == selected_browser_index_);

        char row_label[192];
        if (entry.is_directory) {
            std::snprintf(row_label, sizeof(row_label), "[DIR]  %s", entry.name);
        } else if (entry.is_script_library) {
            std::snprintf(row_label, sizeof(row_label), "[LIB]  %s  (%.1f KB)",
                          entry.name, static_cast<double>(entry.size_bytes) / 1024.0);
        } else if (entry.is_model_asset) {
            std::snprintf(row_label, sizeof(row_label), "[GLTF] %s  (%.1f KB)",
                          entry.name, static_cast<double>(entry.size_bytes) / 1024.0);
        } else {
            std::snprintf(row_label, sizeof(row_label), "       %s  (%.1f KB)",
                          entry.name, static_cast<double>(entry.size_bytes) / 1024.0);
        }

        const bool pushed_color = entry.is_directory || entry.is_script_library || entry.is_model_asset;
        if (entry.is_directory) {
            ImGui::PushStyleColor(ImGuiCol_Text, theme::kAccentBlueHover);
        } else if (entry.is_script_library) {
            ImGui::PushStyleColor(ImGuiCol_Text, theme::kSuccessGreen);
        } else if (entry.is_model_asset) {
            ImGui::PushStyleColor(ImGuiCol_Text, theme::kWarnAmber);
        }

        ImGui::PushID(static_cast<int>(i));
        const bool clicked = ImGui::Selectable(row_label, is_sel, ImGuiSelectableFlags_AllowDoubleClick);
        ImGui::PopID();
        if (pushed_color) {
            ImGui::PopStyleColor();
        }

        if (clicked) {
            selected_browser_index_ = static_cast<int>(i);
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                if (entry.is_directory) {
                    browser_dir_ = std::filesystem::path(entry.full_path);
                    refresh_asset_browser();
                    break;
                } else if (entry.is_script_library && selected_node_id_ != scene::kInvalidNodeId) {
                    if (scene::SceneNode* target = scene_.find_node(selected_node_id_)) {
                        scene::Scene::set_node_script(*target, entry.full_path);
                        const bool is_sim_active =
                            (sim_state_ == SimulationState::Playing || sim_state_ == SimulationState::Paused);
                        script_host_.sync_node(target->id, target->script_path, target->script_enabled,
                                               is_sim_active && target->active, target->active);
                        if (sim_state_ == SimulationState::Paused) {
                            script_host_.pause_all();
                        }
                    }
                } else if (entry.is_model_asset) {
                    spawn_or_assign_model_from_browser(entry.full_path);
                }
            }
        }
    }
    ImGui::EndChild();

    ImGui::End();
}

void EditorApp::draw_output_console_panel() {
    ImGui::Begin("Output Console");

    if (ImGui::Button("Clear")) {
        console_.clear();
        last_console_seq_ = console_.sequence();
    }
    ImGui::SameLine();
    ImGui::Checkbox("INFO", &show_info_);
    ImGui::SameLine();
    ImGui::Checkbox("WARN", &show_warn_);
    ImGui::SameLine();
    ImGui::Checkbox("ERROR", &show_error_);
    ImGui::SameLine();
    ImGui::Checkbox("Auto-scroll", &console_auto_scroll_);
    ImGui::Separator();

    ImGui::BeginChild("##ConsoleScroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    const std::size_t total = console_.count();
    for (std::size_t i = 0; i < total; ++i) {
        const LogEntry& e = console_.at(i);
        if ((e.level == IRIGE_LOG_INFO && !show_info_) ||
            (e.level == IRIGE_LOG_WARN && !show_warn_) ||
            (e.level == IRIGE_LOG_ERROR && !show_error_)) {
            continue;
        }

        const char* tag = (e.level == IRIGE_LOG_ERROR) ? "ERROR"
                        : (e.level == IRIGE_LOG_WARN)  ? "WARN "
                                                       : "INFO ";
        const ImVec4 col = (e.level == IRIGE_LOG_ERROR) ? theme::kErrorRed
                         : (e.level == IRIGE_LOG_WARN)  ? theme::kWarnAmber
                                                        : theme::kAccentBlueHover;

        ImGui::TextColored(col, "[%6.2fs %s]", e.timestamp_sec, tag);
        ImGui::SameLine();
        ImGui::TextUnformatted(e.message);
    }

    const std::uint64_t seq = console_.sequence();
    if (console_auto_scroll_ && seq != last_console_seq_) {
        ImGui::SetScrollHereY(1.0f);
    }
    last_console_seq_ = seq;
    ImGui::EndChild();

    ImGui::End();
}

void EditorApp::tick_and_render(core::LinearArena& frame_arena, core::FrameTimer& timer) {
    const double dt = timer.tick();
    elapsed_time_ += dt;
    frame_arena.reset();

    glfwPollEvents();

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();

    const ImGuiIO& io = ImGui::GetIO();

    // Esc exits viewport mouse-look; Ctrl+Q closes editor cleanly
    if (glfwGetKey(window_, GLFW_KEY_ESCAPE) == GLFW_PRESS && viewport_looking_) {
        viewport_looking_ = false;
    }
    if ((glfwGetKey(window_, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS ||
         glfwGetKey(window_, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS) &&
        glfwGetKey(window_, GLFW_KEY_Q) == GLFW_PRESS) {
        glfwSetWindowShouldClose(window_, GLFW_TRUE);
    }

    const bool f1 = !io.WantTextInput && (glfwGetKey(window_, GLFW_KEY_F1) == GLFW_PRESS);
    if (f1 && !prev_f1_) {
        set_wireframe(!wireframe_);
    }
    prev_f1_ = f1;

    draw_dockspace();
    draw_scene_tree_panel();
    draw_inspector_panel();

    if (terrain_dirty_) {
        regenerate_terrain();
    }

    draw_viewport_panel_and_render(frame_arena, timer);
    draw_asset_browser_panel();
    draw_output_console_panel();
    draw_top_toolbar(frame_arena, timer);

    ImGui::Render();

    int fb_w = 1;
    int fb_h = 1;
    glfwGetFramebufferSize(window_, &fb_w, &fb_h);
    renderer_->begin_backbuffer_pass(fb_w, fb_h);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

    glfwSwapBuffers(window_);
}

}  // namespace irige::editor
