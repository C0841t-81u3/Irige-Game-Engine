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
#include <glm/gtc/type_ptr.hpp>
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <ImGuizmo.h>

#include "editor/theme.hpp"
#include "irige/c_api.h"
#include "scene/scene_serializer.hpp"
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

bool is_scene_file_ext(const std::filesystem::path& p) {
    return p.extension().string() == ".irige" && p.filename() != "project.irige";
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
        case scene::NodeType::CharacterBody3D:  return "[Body]";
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
    const std::filesystem::path& engine_root,
    std::string_view raw_path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path direct(raw_path);
    if (direct.is_absolute() && fs::exists(direct, ec)) {
        return direct.string();
    }
    const fs::path p_proj = project_root / direct;
    if (!project_root.empty() && fs::exists(p_proj, ec)) {
        return p_proj.string();
    }
    if (fs::exists(direct, ec)) {
        return direct.string();
    }
    const fs::path p_exe = exe_dir / direct;
    if (!exe_dir.empty() && fs::exists(p_exe, ec)) {
        return p_exe.string();
    }
    const fs::path p_eng = engine_root / direct;
    if (!engine_root.empty() && fs::exists(p_eng, ec)) {
        return p_eng.string();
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
    const std::filesystem::path& engine_root,
    bool persist_layout,
    const ProjectManifest* initial_project,
    const std::filesystem::path& history_file) {
    window_ = window;
    renderer_ = renderer;
    exe_dir_ = exe_dir;
    engine_root_ = engine_root;
    active_project_ = (initial_project && !initial_project->root_dir.empty())
        ? *initial_project
        : ProjectManager::starter_project(engine_root_);
    project_root_ = active_project_.root_dir;
    browser_dir_ = project_root_;
    project_manager_.configure(engine_root_, exe_dir_, history_file);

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

    if (!mesh_library_.create()) {
        log_message(IRIGE_LOG_ERROR, "[RHI] Failed to create static mesh megabuffer");
        return false;
    }

    const std::string inst_vert = resolve_asset_file(exe_dir_, project_root_, engine_root_, "shaders/pbr_instanced.vert");
    const std::string inst_frag = resolve_asset_file(exe_dir_, project_root_, engine_root_, "shaders/pbr_instanced.frag");
    if (!instanced_pass_.init(inst_vert, inst_frag)) {
        log_message(IRIGE_LOG_ERROR, "[RHI] Failed to initialize GPU indirect instanced pass");
        return false;
    }

    const rhi::ShadowShaderPaths shadow_paths{
        resolve_asset_file(exe_dir_, project_root_, engine_root_, "shaders/shadow_terrain.vert"),
        resolve_asset_file(exe_dir_, project_root_, engine_root_, "shaders/shadow_terrain.frag"),
        resolve_asset_file(exe_dir_, project_root_, engine_root_, "shaders/shadow_instanced.vert"),
        resolve_asset_file(exe_dir_, project_root_, engine_root_, "shaders/shadow_instanced.frag"),
        resolve_asset_file(exe_dir_, project_root_, engine_root_, "shaders/shadow_mesh.vert"),
        resolve_asset_file(exe_dir_, project_root_, engine_root_, "shaders/shadow_mesh.frag"),
    };
    if (!shadow_pass_.init(shadow_paths, static_cast<int>(scene_.sun().shadow_resolution))) {
        log_message(IRIGE_LOG_ERROR, "[RHI] Failed to initialize directional shadow pass");
        return false;
    }

    const std::string mesh_vert = resolve_asset_file(exe_dir_, project_root_, engine_root_, "shaders/pbr_mesh.vert");
    const std::string mesh_frag = resolve_asset_file(exe_dir_, project_root_, engine_root_, "shaders/pbr_mesh.frag");
    if (!mesh_pass_.init(mesh_vert, mesh_frag)) {
        log_message(IRIGE_LOG_ERROR, "[RHI] Failed to initialize glTF PBR mesh pass");
        return false;
    }

    ecs_world_ = irige_ecs_create(IRIGE_ECS_MAX_ENTITIES);
    ecs_play_snapshot_ = irige_ecs_create(IRIGE_ECS_MAX_ENTITIES);
    physics_world_ = irige_physics_create(IRIGE_PHYSICS_MAX_COLLIDERS);
    if (!ecs_world_ || !ecs_play_snapshot_ || !physics_world_) {
        log_message(IRIGE_LOG_ERROR, "[ECS/Physics] Failed to allocate Rust ECS or Physics worlds");
        return false;
    }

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
        &EditorApp::api_get_character_grounded,
        &EditorApp::api_apply_character_impulse,
    };
    script_host_.init(engine_api, exe_dir_);

    std::error_code ec;
    bool loaded_project_scene = false;
    if (initial_project != nullptr && !active_project_.main_scene.empty()) {
        const std::filesystem::path candidate = project_root_ / active_project_.main_scene;
        const std::string resolved_scene = resolve_asset_file(
            exe_dir_, project_root_, engine_root_, active_project_.main_scene);
        const std::filesystem::path scene_to_load = std::filesystem::exists(candidate, ec)
            ? candidate
            : std::filesystem::path(resolved_scene);
        if (std::filesystem::exists(scene_to_load, ec)) {
            loaded_project_scene = load_scene(scene_to_load);
        }
    }

    if (!loaded_project_scene) {
        regenerate_terrain(true);
        if (scene::SceneNode* pillar = scene_.find_node(scene_.sample_pillar_node_id())) {
            pillar->transform.position.y = sample_scene_terrain_height(
                scene_, pillar->transform.position.x, pillar->transform.position.z);
            assign_node_model(*pillar, pillar->asset_path);
        }
        if (scene::SceneNode* player = scene_.find_node(scene_.player_node_id())) {
            player->transform.position.y = sample_scene_terrain_height(
                scene_, player->transform.position.x, player->transform.position.z);
            player->character_state.position[0] = player->transform.position.x;
            player->character_state.position[1] = player->transform.position.y;
            player->character_state.position[2] = player->transform.position.z;
            player->character_state.is_grounded = 1u;
        }
        sync_physics_colliders();
        respawn_swarm();
        attach_default_example_scripts();
        current_scene_path_.clear();
        clear_scene_dirty();
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;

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
    update_window_title();

    const IrigeEngineProbe probe = irige_core_probe();
    const auto& dev = renderer_->device_info();
    char buf[256];
    std::snprintf(buf, sizeof(buf), "[Core] %s v%u.%u.%u (ABI v%u, %s)",
                  probe.engine_name, probe.version.major, probe.version.minor, probe.version.patch,
                  probe.version.abi_version, probe.core_backend);
    log_message(IRIGE_LOG_INFO, buf);
    std::snprintf(buf, sizeof(buf), "[RHI/OpenGL45] GPU: %s (%s)", dev.renderer.c_str(), dev.vendor.c_str());
    log_message(IRIGE_LOG_INFO, buf);
    log_message(IRIGE_LOG_INFO, "[Editor] Stage 6 workspace ready (Spatial-Hash Physics + CharacterBody3D + Spring-Arm).");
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

    if (physics_world_) {
        irige_physics_destroy(physics_world_);
        physics_world_ = nullptr;
    }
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

    if (node_id == self->scene_.camera_node_id() && !self->follow_camera_active_) {
        self->scene_.sync_to_camera(self->camera_);
    } else if (node_id == self->scene_.sun_node_id()) {
        self->scene_.sync_to_sun_from_node();
    }
    if (node->type == scene::NodeType::MeshInstance) {
        self->colliders_dirty_ = true;
    } else if (node->type == scene::NodeType::CharacterBody3D) {
        node->character_state.position[0] = node->transform.position.x;
        node->character_state.position[1] = node->transform.position.y;
        node->character_state.position[2] = node->transform.position.z;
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

int EditorApp::api_get_character_grounded(void* ctx, IrigeNodeId node_id) {
    const auto* self = static_cast<const EditorApp*>(ctx);
    if (!self) {
        return 0;
    }
    const scene::SceneNode* node = self->scene_.find_node(node_id);
    if (!node || node->type != scene::NodeType::CharacterBody3D) {
        node = self->scene_.find_node(self->scene_.player_node_id());
    }
    if (!node || node->type != scene::NodeType::CharacterBody3D) {
        return 0;
    }
    return node->character_state.is_grounded != 0 ? 1 : 0;
}

int EditorApp::api_apply_character_impulse(void* ctx, IrigeNodeId node_id, const IrigeVec3* impulse) {
    auto* self = static_cast<EditorApp*>(ctx);
    if (!self || !impulse) {
        return 0;
    }
    if (!std::isfinite(impulse->x) || !std::isfinite(impulse->y) || !std::isfinite(impulse->z)) {
        return 0;
    }
    scene::SceneNode* node = self->scene_.find_node(node_id);
    if (!node || node->type != scene::NodeType::CharacterBody3D) {
        node = self->scene_.find_node(self->scene_.player_node_id());
    }
    if (!node || node->type != scene::NodeType::CharacterBody3D) {
        return 0;
    }
    node->character_state.velocity[0] += impulse->x;
    node->character_state.velocity[1] += impulse->y;
    node->character_state.velocity[2] += impulse->z;
    if (impulse->y > 0.1f) {
        node->character_state.is_grounded = 0u;
    }
    return 1;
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
        colliders_dirty_ = true;
        return true;
    }

    scene::Scene::set_node_asset(node, raw_path);
    const std::string resolved = resolve_asset_file(exe_dir_, project_root_, engine_root_, raw_path);

    for (std::size_t i = 0; i < kMaxModelAssets; ++i) {
        if (model_cache_[i].loaded &&
            (std::string_view(model_cache_[i].path) == resolved ||
             std::string_view(model_cache_[i].path) == raw_path)) {
            node.model_cache_idx = static_cast<int>(i);
            colliders_dirty_ = true;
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
    colliders_dirty_ = true;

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
        if (assign_node_model(*sel, raw_path)) {
            mark_scene_dirty();
        }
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
        mark_scene_dirty();
    }
}

void EditorApp::sync_physics_colliders() noexcept {
    if (!physics_world_) {
        colliders_dirty_ = false;
        return;
    }
    irige_physics_clear_colliders(physics_world_);

    for (const scene::SceneNode& node : scene_.nodes()) {
        if (!node.active || node.type != scene::NodeType::MeshInstance) {
            continue;
        }
        const assets::GpuMeshModel* model = cached_model(node.model_cache_idx);
        if (!model || !model->is_valid()) {
            continue;
        }

        const glm::mat4 world_m = scene_.world_matrix(node.id);
        const glm::vec3 local_center = (model->aabb_min + model->aabb_max) * 0.5f;
        const glm::vec3 local_half = glm::max((model->aabb_max - model->aabb_min) * 0.5f, glm::vec3{0.02f});

        const glm::vec3 c0{world_m[0]};
        const glm::vec3 c1{world_m[1]};
        const glm::vec3 c2{world_m[2]};
        const float sx = std::max(glm::length(c0), 1e-4f);
        const float sy = std::max(glm::length(c1), 1e-4f);
        const float sz = std::max(glm::length(c2), 1e-4f);

        const glm::vec3 world_center = glm::vec3(world_m * glm::vec4{local_center, 1.0f});
        const glm::vec3 world_half{local_half.x * sx, local_half.y * sy, local_half.z * sz};
        const float basis[9] = {
            c0.x / sx, c0.y / sx, c0.z / sx,
            c1.x / sy, c1.y / sy, c1.z / sy,
            c2.x / sz, c2.y / sz, c2.z / sz,
        };
        irige_physics_add_obb_collider(physics_world_, &world_center.x, &world_half.x, basis);
    }

    irige_physics_rebuild_grid(physics_world_);
    colliders_dirty_ = false;
}

scene::SceneNode* EditorApp::find_follow_character() noexcept {
    if (scene::SceneNode* p = scene_.find_node(scene_.player_node_id())) {
        if (p->active && p->type == scene::NodeType::CharacterBody3D && p->character.follow_camera) {
            return p;
        }
    }
    for (scene::SceneNode& node : scene_.nodes()) {
        if (node.active && node.type == scene::NodeType::CharacterBody3D && node.character.follow_camera) {
            return &node;
        }
    }
    return nullptr;
}

void EditorApp::update_follow_camera_transform(
    const scene::SceneNode& player,
    float dt,
    bool snap_immediate) noexcept {
    const auto& ch = player.character;
    const auto& ts = scene_.terrain();

    const float yaw_rad = glm::radians(follow_yaw_deg_);
    const float pitch_rad = glm::radians(follow_pitch_deg_);
    const glm::vec3 cam_fwd = glm::normalize(glm::vec3{
        std::cos(yaw_rad) * std::cos(pitch_rad),
        std::sin(pitch_rad),
        std::sin(yaw_rad) * std::cos(pitch_rad),
    });
    const glm::vec3 flat_fwd = glm::normalize(glm::vec3{std::cos(yaw_rad), 0.0f, std::sin(yaw_rad)});
    const glm::vec3 flat_right = glm::normalize(glm::cross(flat_fwd, glm::vec3{0.0f, 1.0f, 0.0f}));

    const glm::vec3 target_pivot =
        player.transform.position +
        glm::vec3{0.0f, ch.pivot_height, 0.0f} +
        flat_right * ch.shoulder_offset;

    const glm::vec3 arm_dir = -cam_fwd;
    const float desired_arm = std::clamp(ch.arm_length, 1.5f, 24.0f);
    const float safe_arm = irige_physics_raycast_spring_arm(
        physics_world_,
        &target_pivot.x,
        &arm_dir.x,
        desired_arm,
        0.25f,
        ts.world_size,
        ts.max_height,
        ts.seed,
        ts.octaves);

    if (snap_immediate) {
        follow_pivot_pos_ = target_pivot;
        follow_current_arm_ = safe_arm;
    } else {
        const float lag_alpha = 1.0f - std::exp(-std::max(1.0f, ch.lag_speed) * std::max(dt, 0.0f));
        follow_pivot_pos_ = glm::mix(follow_pivot_pos_, target_pivot, lag_alpha);
        if (safe_arm < follow_current_arm_) {
            follow_current_arm_ = safe_arm;
        } else {
            follow_current_arm_ = glm::mix(follow_current_arm_, safe_arm, lag_alpha);
        }
    }

    glm::vec3 cam_pos = follow_pivot_pos_ + arm_dir * follow_current_arm_;
    const float ground_under_cam = sample_scene_terrain_height(scene_, cam_pos.x, cam_pos.z) + 0.35f;
    if (cam_pos.y < ground_under_cam) {
        cam_pos.y = ground_under_cam;
    }

    camera_.position = cam_pos;
    camera_.yaw_deg = follow_yaw_deg_;
    camera_.pitch_deg = follow_pitch_deg_;
}

void EditorApp::set_character_test_input(float forward, float right, bool sprint, bool jump) noexcept {
    has_test_char_input_ = true;
    test_char_fwd_ = forward;
    test_char_right_ = right;
    test_char_sprint_ = sprint;
    test_char_jump_ = jump;
}

void EditorApp::regenerate_terrain(bool ground_starter_nodes) {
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
    if (ground_starter_nodes) {
        if (scene::SceneNode* pillar = scene_.find_node(scene_.sample_pillar_node_id())) {
            pillar->transform.position.y = sample_scene_terrain_height(
                scene_, pillar->transform.position.x, pillar->transform.position.z);
        }
        if (scene::SceneNode* player = scene_.find_node(scene_.player_node_id())) {
            player->transform.position.y = sample_scene_terrain_height(
                scene_, player->transform.position.x, player->transform.position.z);
            player->character_state.position[0] = player->transform.position.x;
            player->character_state.position[1] = player->transform.position.y;
            player->character_state.position[2] = player->transform.position.z;
            player->character_state.is_grounded = 1u;
        }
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

void EditorApp::rebuild_scene_gpu_and_ecs() {
    regenerate_terrain(false);
    respawn_swarm();

    for (scene::SceneNode& node : scene_.nodes()) {
        node.model_cache_idx = -1;
        if (node.type == scene::NodeType::MeshInstance && node.asset_path[0] != '\0') {
            assign_node_model(node, node.asset_path);
        } else if (node.type == scene::NodeType::CharacterBody3D) {
            node.character_state.position[0] = node.transform.position.x;
            node.character_state.position[1] = node.transform.position.y;
            node.character_state.position[2] = node.transform.position.z;
            node.character_state.velocity[0] = 0.0f;
            node.character_state.velocity[1] = 0.0f;
            node.character_state.velocity[2] = 0.0f;
        }
    }

    sync_physics_colliders();

    script_host_.stop_all();
    script_host_.prune_missing_nodes(scene_);
    for (const scene::SceneNode& node : scene_.nodes()) {
        if (node.script_path[0] != '\0') {
            script_host_.sync_node(node.id, node.script_path, node.script_enabled, false, node.active);
        }
    }

    shadow_pass_.resize(static_cast<int>(scene_.sun().shadow_resolution));
    scene_.sync_from_sun_to_node();
    focus_anim_active_ = false;
}

void EditorApp::update_window_title() noexcept {
    if (!window_) {
        return;
    }
    std::string scene_label = "Untitled.irige";
    if (!current_scene_path_.empty()) {
        scene_label = current_scene_path_.filename().string();
    }
    char title_buf[256];
    std::snprintf(title_buf, sizeof(title_buf), "Irige Game Engine | %s - %s%s",
                  active_project_.name.empty() ? "Project" : active_project_.name.c_str(),
                  scene_label.c_str(),
                  scene_dirty_ ? "*" : "");
    if (std::strcmp(title_buf, last_window_title_) != 0) {
        copy_cstr(last_window_title_, sizeof(last_window_title_), title_buf);
        glfwSetWindowTitle(window_, last_window_title_);
    }
}

void EditorApp::mark_scene_dirty() noexcept {
    if (!scene_dirty_) {
        scene_dirty_ = true;
        update_window_title();
    }
}

void EditorApp::clear_scene_dirty() noexcept {
    if (scene_dirty_) {
        scene_dirty_ = false;
    }
    update_window_title();
}

bool EditorApp::new_scene() {
    if (sim_state_ != SimulationState::Stopped) {
        stop_play_mode();
    }
    has_play_snapshot_ = false;
    scene_.reset_default(scene_.terrain().quality);
    scene_.sync_to_camera(camera_);
    if (scene::SceneNode* pillar = scene_.find_node(scene_.sample_pillar_node_id())) {
        pillar->transform.position.y = sample_scene_terrain_height(
            scene_, pillar->transform.position.x, pillar->transform.position.z);
    }
    if (scene::SceneNode* player = scene_.find_node(scene_.player_node_id())) {
        player->transform.position.y = sample_scene_terrain_height(
            scene_, player->transform.position.x, player->transform.position.z);
    }
    rebuild_scene_gpu_and_ecs();
    attach_default_example_scripts();
    selected_node_id_ = (scene_.sample_pillar_node_id() != scene::kInvalidNodeId)
        ? scene_.sample_pillar_node_id()
        : scene_.terrain_node_id();
    current_scene_path_.clear();
    clear_scene_dirty();
    log_message(IRIGE_LOG_INFO, "[Scene] Created new default scene");
    return true;
}

bool EditorApp::save_scene(const std::filesystem::path& path) {
    if (path.empty()) {
        log_message(IRIGE_LOG_ERROR, "[Scene] Cannot save to empty scene path");
        return false;
    }
    namespace fs = std::filesystem;
    const fs::path resolved = path.is_absolute() ? path : (project_root_ / path);
    scene_.sync_from_camera(camera_);

    std::string err;
    if (!scene::SceneSerializer::save(resolved, scene_, camera_, err)) {
        char buf[384];
        std::snprintf(buf, sizeof(buf), "[Scene] Save failed: %s", err.c_str());
        log_message(IRIGE_LOG_ERROR, buf);
        return false;
    }

    current_scene_path_ = resolved;
    clear_scene_dirty();
    refresh_asset_browser();

    char buf[384];
    std::snprintf(buf, sizeof(buf), "[Scene] Saved '%s'", resolved.string().c_str());
    log_message(IRIGE_LOG_INFO, buf);
    return true;
}

bool EditorApp::load_scene(const std::filesystem::path& path) {
    if (path.empty()) {
        log_message(IRIGE_LOG_ERROR, "[Scene] Empty scene load path");
        return false;
    }
    if (sim_state_ != SimulationState::Stopped) {
        stop_play_mode();
    }
    has_play_snapshot_ = false;

    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path resolved = path;
    if (!resolved.is_absolute()) {
        const std::string found = resolve_asset_file(
            exe_dir_, project_root_, engine_root_, path.string());
        if (fs::exists(found, ec)) {
            resolved = fs::path(found);
        } else {
            resolved = project_root_ / path;
        }
    }

    scene::Scene loaded_scene;
    scene::Camera loaded_cam = camera_;
    std::string err;
    if (!scene::SceneSerializer::load(resolved, loaded_scene, loaded_cam, err)) {
        char buf[384];
        std::snprintf(buf, sizeof(buf), "[Scene] Load failed: %s", err.c_str());
        log_message(IRIGE_LOG_ERROR, buf);
        return false;
    }

    scene_ = loaded_scene;
    camera_ = loaded_cam;
    rebuild_scene_gpu_and_ecs();

    if (scene_.sample_pillar_node_id() != scene::kInvalidNodeId) {
        selected_node_id_ = scene_.sample_pillar_node_id();
    } else if (scene_.terrain_node_id() != scene::kInvalidNodeId) {
        selected_node_id_ = scene_.terrain_node_id();
    } else {
        selected_node_id_ = scene_.root_id();
    }

    current_scene_path_ = resolved;
    clear_scene_dirty();
    if (imgui_initialized_) {
        refresh_asset_browser();
    }

    char buf[384];
    std::snprintf(buf, sizeof(buf), "[Scene] Loaded '%s' (%zu nodes, %u entities)",
                  resolved.filename().string().c_str(),
                  scene_.node_count(),
                  last_total_entities_);
    log_message(IRIGE_LOG_INFO, buf);
    return true;
}

bool EditorApp::switch_project(const ProjectManifest& project) {
    if (sim_state_ != SimulationState::Stopped) {
        stop_play_mode();
    }
    has_play_snapshot_ = false;

    active_project_ = project;
    project_root_ = project.root_dir.empty() ? engine_root_ : project.root_dir;
    browser_dir_ = project_root_;

    // Reset cached models cleanly when switching project contexts
    for (auto& slot : model_cache_) {
        slot.model.destroy();
        slot.path[0] = '\0';
        slot.loaded = false;
    }

    bool ok = false;
    std::error_code ec;
    if (!active_project_.main_scene.empty()) {
        const std::filesystem::path candidate = project_root_ / active_project_.main_scene;
        const std::string resolved = resolve_asset_file(
            exe_dir_, project_root_, engine_root_, active_project_.main_scene);
        const std::filesystem::path target = std::filesystem::exists(candidate, ec)
            ? candidate
            : std::filesystem::path(resolved);
        if (std::filesystem::exists(target, ec)) {
            ok = load_scene(target);
        }
    }
    if (!ok) {
        new_scene();
    }
    refresh_asset_browser();
    update_window_title();

    char msg[256];
    std::snprintf(msg, sizeof(msg), "[Project] Switched to '%s'", active_project_.name.c_str());
    log_message(IRIGE_LOG_INFO, msg);
    return true;
}

scene::LocalBounds EditorApp::lookup_bounds_cb(const scene::SceneNode& node, void* user_data) noexcept {
    const auto* self = static_cast<const EditorApp*>(user_data);
    return self ? self->lookup_node_bounds(node) : scene::LocalBounds{};
}

scene::LocalBounds EditorApp::lookup_node_bounds(const scene::SceneNode& node) const noexcept {
    if (node.type == scene::NodeType::MeshInstance) {
        if (const assets::GpuMeshModel* model = cached_model(node.model_cache_idx)) {
            return scene::LocalBounds{model->aabb_min, model->aabb_max, true};
        }
    }
    return scene::LocalBounds{};
}

scene::NodeId EditorApp::pick_viewport_point(
    glm::vec2 point_px,
    glm::vec2 rect_min_px,
    glm::vec2 rect_size_px) const noexcept {
    const float aspect = rect_size_px.x / std::max(1.0f, rect_size_px.y);
    const glm::mat4 view = camera_.view_matrix();
    const glm::mat4 proj = camera_.projection_matrix(aspect);
    const scene::Ray ray = scene::screen_point_to_ray(point_px, rect_min_px, rect_size_px, view, proj);
    const scene::PickResult res = scene::pick_scene_node(
        scene_,
        ray,
        &EditorApp::lookup_bounds_cb,
        const_cast<EditorApp*>(this),
        scene_.camera_node_id());
    return res.hit ? res.node_id : scene::kInvalidNodeId;
}

void EditorApp::frame_selected_node() noexcept {
    const scene::NodeId target_id = (selected_node_id_ != scene::kInvalidNodeId)
        ? selected_node_id_
        : scene_.root_id();
    const scene::SceneNode* target = scene_.find_node(target_id);
    if (!target || target_id == scene_.camera_node_id()) {
        return;
    }

    glm::vec3 center{0.0f};
    float radius = 10.0f;
    scene::compute_node_focus_bounds(
        scene_, target_id, &EditorApp::lookup_bounds_cb, this, center, radius);

    const float half_fov_tan = std::max(0.15f, std::tan(glm::radians(camera_.fov_deg * 0.5f)));
    const float dist = std::clamp((radius * 1.45f) / half_fov_tan, 5.0f, 160.0f);

    glm::vec3 view_dir = camera_.forward();
    if (view_dir.y > -0.15f) {
        view_dir.y = -0.35f;
        view_dir = glm::normalize(view_dir);
    }

    glm::vec3 dest_pos = center - view_dir * dist;
    if (camera_.clamp_to_terrain) {
        const float min_y = sample_scene_terrain_height(scene_, dest_pos.x, dest_pos.z) + 2.5f;
        if (dest_pos.y < min_y) {
            dest_pos.y = min_y;
        }
    }

    const glm::vec3 to_target = glm::normalize(center - dest_pos);
    const float target_pitch = std::clamp(glm::degrees(std::asin(std::clamp(to_target.y, -1.0f, 1.0f))), -85.0f, 85.0f);
    const float target_yaw = glm::degrees(std::atan2(to_target.z, to_target.x));

    focus_start_pos_ = camera_.position;
    focus_target_pos_ = dest_pos;
    focus_start_yaw_ = camera_.yaw_deg;
    focus_target_yaw_ = target_yaw;
    // Wrap yaw shortest path
    while (focus_target_yaw_ - focus_start_yaw_ > 180.0f) {
        focus_target_yaw_ -= 360.0f;
    }
    while (focus_target_yaw_ - focus_start_yaw_ < -180.0f) {
        focus_target_yaw_ += 360.0f;
    }
    focus_start_pitch_ = camera_.pitch_deg;
    focus_target_pitch_ = target_pitch;
    focus_elapsed_ = 0.0f;
    focus_anim_active_ = true;
}

void EditorApp::refresh_scene_modal_files() {
    modal_scene_files_.clear();
    namespace fs = std::filesystem;
    std::error_code ec;

    auto scan_dir = [&](const fs::path& dir) {
        if (dir.empty() || !fs::exists(dir, ec) || !fs::is_directory(dir, ec)) {
            return;
        }
        for (const auto& entry : fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec)) {
            if (entry.is_regular_file(ec) && is_scene_file_ext(entry.path())) {
                modal_scene_files_.push_back(entry.path().lexically_normal().string());
            }
        }
    };

    scan_dir(project_root_ / "scenes");
    scan_dir(project_root_ / "assets" / "scenes");
    if (engine_root_ != project_root_) {
        scan_dir(engine_root_ / "assets" / "scenes");
    }
    std::sort(modal_scene_files_.begin(), modal_scene_files_.end());
    modal_scene_files_.erase(
        std::unique(modal_scene_files_.begin(), modal_scene_files_.end()),
        modal_scene_files_.end());
}

void EditorApp::open_scene_dialog() {
    refresh_scene_modal_files();
    scene_modal_error_[0] = '\0';
    if (!current_scene_path_.empty()) {
        copy_cstr(scene_modal_path_, sizeof(scene_modal_path_), current_scene_path_.string());
    } else if (!modal_scene_files_.empty()) {
        copy_cstr(scene_modal_path_, sizeof(scene_modal_path_), modal_scene_files_[0]);
    } else {
        copy_cstr(scene_modal_path_, sizeof(scene_modal_path_),
                  (project_root_ / "scenes" / "main.irige").string());
    }
    request_open_scene_modal_ = true;
}

void EditorApp::save_scene_current_or_prompt() {
    if (!current_scene_path_.empty()) {
        save_scene(current_scene_path_);
        return;
    }
    scene_modal_error_[0] = '\0';
    const std::filesystem::path default_out = project_root_ / "scenes" / "main.irige";
    copy_cstr(scene_modal_path_, sizeof(scene_modal_path_), default_out.string());
    request_save_scene_modal_ = true;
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
        item.is_scene_file = !item.is_directory && is_scene_file_ext(p);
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

        sync_physics_colliders();
        for (scene::SceneNode& node : scene_.nodes()) {
            if (node.type == scene::NodeType::CharacterBody3D) {
                const float gh = sample_scene_terrain_height(
                    scene_, node.transform.position.x, node.transform.position.z);
                node.character_state.position[0] = node.transform.position.x;
                node.character_state.position[1] = node.transform.position.y;
                node.character_state.position[2] = node.transform.position.z;
                node.character_state.velocity[0] = 0.0f;
                node.character_state.velocity[1] = 0.0f;
                node.character_state.velocity[2] = 0.0f;
                node.character_state.floor_normal[0] = 0.0f;
                node.character_state.floor_normal[1] = 1.0f;
                node.character_state.floor_normal[2] = 0.0f;
                node.character_state.coyote_timer = 0.0f;
                node.character_state.is_grounded =
                    (std::abs(node.transform.position.y - gh) <= 0.35f) ? 1u : 0u;
                node.character_state.on_steep_slope = 0u;
            }
        }

        if (const scene::SceneNode* follow = find_follow_character()) {
            follow_camera_active_ = true;
            follow_yaw_deg_ = -90.0f;
            follow_pitch_deg_ = -18.0f;
            focus_anim_active_ = false;
            update_follow_camera_transform(*follow, 0.0f, true);
        } else {
            follow_camera_active_ = false;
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
    follow_camera_active_ = false;
    viewport_looking_ = false;
    has_test_char_input_ = false;
    play_input_fwd_ = 0.0f;
    play_input_right_ = 0.0f;
    play_input_sprint_ = false;
    play_input_jump_ = false;

    if (has_play_snapshot_) {
        scene_.restore_snapshot(play_snapshot_, camera_);
        has_play_snapshot_ = false;
    }
    if (ecs_world_ && ecs_play_snapshot_) {
        irige_ecs_copy(ecs_world_, ecs_play_snapshot_);
        last_total_entities_ = irige_ecs_count(ecs_world_);
    }
    sync_physics_colliders();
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
            scene_modal_error_[0] = '\0';
            if (!current_scene_path_.empty()) {
                copy_cstr(scene_modal_path_, sizeof(scene_modal_path_), current_scene_path_.string());
            } else {
                copy_cstr(scene_modal_path_, sizeof(scene_modal_path_),
                          (project_root_ / "scenes" / "main.irige").string());
            }
            request_save_scene_modal_ = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Quit", "Ctrl+Q") && window_) {
            glfwSetWindowShouldClose(window_, GLFW_TRUE);
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Project")) {
        if (ImGui::MenuItem("Project Manager...")) {
            project_manager_.refresh_recent();
            project_manager_open_ = true;
        }
        ImGui::EndMenu();
    }

    ImGui::EndMainMenuBar();
}

void EditorApp::draw_scene_file_modals() {
    if (request_open_scene_modal_) {
        ImGui::OpenPopup("Open Scene");
        request_open_scene_modal_ = false;
    }
    if (request_save_scene_modal_) {
        ImGui::OpenPopup("Save Scene As");
        request_save_scene_modal_ = false;
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(540.0f, 320.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Open Scene", nullptr, ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextColored(theme::kAccentBlueHover, "Discovered .irige Scenes");
        ImGui::BeginChild("##OpenSceneList", ImVec2(0.0f, 160.0f), ImGuiChildFlags_Borders);
        if (modal_scene_files_.empty()) {
            ImGui::TextColored(theme::kTextMuted, "No .irige scenes found under scenes/ or assets/scenes/.");
        }
        for (const auto& file : modal_scene_files_) {
            const bool selected = (std::string_view(scene_modal_path_) == file);
            if (ImGui::Selectable(file.c_str(), selected, ImGuiSelectableFlags_AllowDoubleClick)) {
                copy_cstr(scene_modal_path_, sizeof(scene_modal_path_), file);
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    if (load_scene(scene_modal_path_)) {
                        ImGui::CloseCurrentPopup();
                    } else {
                        copy_cstr(scene_modal_error_, sizeof(scene_modal_error_),
                                  "Failed to load selected .irige scene (see Console).");
                    }
                }
            }
        }
        ImGui::EndChild();

        ImGui::Spacing();
        ImGui::InputText("Path", scene_modal_path_, sizeof(scene_modal_path_));
        if (scene_modal_error_[0] != '\0') {
            ImGui::TextColored(theme::kErrorRed, "%s", scene_modal_error_);
        }
        if (ImGui::Button("Load Scene", ImVec2(120.0f, 0.0f))) {
            if (load_scene(scene_modal_path_)) {
                ImGui::CloseCurrentPopup();
            } else {
                copy_cstr(scene_modal_error_, sizeof(scene_modal_error_),
                          "Failed to load scene file (see Console).");
            }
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
        ImGui::InputText("Save Path", scene_modal_path_, sizeof(scene_modal_path_));
        if (scene_modal_error_[0] != '\0') {
            ImGui::TextColored(theme::kErrorRed, "%s", scene_modal_error_);
        }
        ImGui::Spacing();
        if (ImGui::Button("Save Scene", ImVec2(120.0f, 0.0f))) {
            if (save_scene(scene_modal_path_)) {
                ImGui::CloseCurrentPopup();
            } else {
                copy_cstr(scene_modal_error_, sizeof(scene_modal_error_),
                          "Failed to save scene (see Console).");
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(100.0f, 0.0f))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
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

    ImGui::SameLine(0.0f, 14.0f);

    auto draw_gizmo_mode_btn = [&](const char* label, GizmoOperation op) {
        const bool active = (gizmo_op_ == op);
        if (active) {
            ImGui::PushStyleColor(ImGuiCol_Button, theme::kAccentBlueActive);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, theme::kAccentBlue);
        }
        if (ImGui::Button(label)) {
            gizmo_op_ = op;
        }
        if (active) {
            ImGui::PopStyleColor(2);
        }
        ImGui::SameLine();
    };

    draw_gizmo_mode_btn("Move [W]", GizmoOperation::Translate);
    draw_gizmo_mode_btn("Rotate [E]", GizmoOperation::Rotate);
    draw_gizmo_mode_btn("Scale [R]", GizmoOperation::Scale);

    if (ImGui::Button(gizmo_world_space_ ? "World" : "Local")) {
        gizmo_world_space_ = !gizmo_world_space_;
    }
    ImGui::SameLine();

    if (gizmo_snap_) {
        ImGui::PushStyleColor(ImGuiCol_Button, theme::kAccentBlueActive);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, theme::kAccentBlue);
    }
    if (ImGui::Button("Snap")) {
        gizmo_snap_ = !gizmo_snap_;
    }
    if (gizmo_snap_) {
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
                mark_scene_dirty();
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
                colliders_dirty_ = true;
            }
        }
        if (ImGui::MenuItem("CharacterBody3D")) {
            create_with_type(scene::NodeType::CharacterBody3D, "Character");
            if (scene::SceneNode* added = scene_.find_node(selected_node_id_)) {
                glm::vec3 fwd = camera_.forward();
                fwd.y = 0.0f;
                if (glm::dot(fwd, fwd) > 1e-4f) {
                    fwd = glm::normalize(fwd);
                } else {
                    fwd = glm::vec3{0.0f, 0.0f, -1.0f};
                }
                const glm::vec3 pos_xz = camera_.position + fwd * 12.0f;
                const float ground_y = sample_scene_terrain_height(scene_, pos_xz.x, pos_xz.z);
                added->transform.position = glm::vec3{pos_xz.x, ground_y, pos_xz.z};
                added->albedo_tint = glm::vec3{0.22f, 0.70f, 0.92f};
                added->character_state.position[0] = pos_xz.x;
                added->character_state.position[1] = ground_y;
                added->character_state.position[2] = pos_xz.z;
                added->character_state.floor_normal[0] = 0.0f;
                added->character_state.floor_normal[1] = 1.0f;
                added->character_state.floor_normal[2] = 0.0f;
                added->character_state.is_grounded = 1u;

                bool another_follow = false;
                for (const auto& existing : scene_.nodes()) {
                    if (existing.id != added->id &&
                        existing.type == scene::NodeType::CharacterBody3D &&
                        existing.character.follow_camera) {
                        another_follow = true;
                        break;
                    }
                }
                added->character.follow_camera = !another_follow;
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
            colliders_dirty_ = true;
            mark_scene_dirty();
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
        if (node->type == scene::NodeType::MeshInstance) {
            colliders_dirty_ = true;
        }
        mark_scene_dirty();
    }

    if (is_core_scene_node(scene_, node->id)) {
        ImGui::Text("Name: %s", node->name);
    } else if (ImGui::InputText("Name", node->name, sizeof(node->name))) {
        mark_scene_dirty();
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
            if (node->type == scene::NodeType::MeshInstance) {
                colliders_dirty_ = true;
            } else if (node->type == scene::NodeType::CharacterBody3D) {
                node->character_state.position[0] = node->transform.position.x;
                node->character_state.position[1] = node->transform.position.y;
                node->character_state.position[2] = node->transform.position.z;
            }
            mark_scene_dirty();
        }
    }

    if (node->id == scene_.camera_node_id()) {
        if (ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
            bool cam_changed = false;
            cam_changed |= ImGui::SliderFloat("FOV (deg)", &camera_.fov_deg, 25.0f, 90.0f, "%.1f");
            cam_changed |= ImGui::SliderFloat("Fly Speed", &camera_.move_speed, 5.0f, 120.0f, "%.1f");
            cam_changed |= ImGui::Checkbox("Clamp Above Terrain", &camera_.clamp_to_terrain);
            if (cam_changed) {
                mark_scene_dirty();
            }
        }
    }

    if (node->id == scene_.sun_node_id()) {
        if (ImGui::CollapsingHeader("Sun & Atmosphere", ImGuiTreeNodeFlags_DefaultOpen)) {
            auto& sun = scene_.sun();
            bool sun_changed = false;
            float azimuth_deg = glm::degrees(sun.azimuth_rad);
            if (ImGui::SliderFloat("Sun Azimuth", &azimuth_deg, 0.0f, 360.0f, "%.1f deg")) {
                sun.azimuth_rad = glm::radians(azimuth_deg);
                node->transform.rotation_deg.y = azimuth_deg;
                sun_changed = true;
            }
            if (ImGui::SliderFloat("Sun Elevation", &sun.elevation_deg, 2.0f, 88.0f, "%.1f deg")) {
                node->transform.rotation_deg.x = -sun.elevation_deg;
                sun_changed = true;
            }
            sun_changed |= ImGui::SliderFloat("Sun Intensity", &sun.intensity, 0.0f, 10.0f, "%.2f");
            sun_changed |= ImGui::ColorEdit3("Sun Color", &sun.color.x);
            sun_changed |= ImGui::SliderFloat("Fog Density", &sun.fog_density, 0.0f, 0.02f, "%.5f");
            if (sun_changed) {
                mark_scene_dirty();
            }
        }
        if (ImGui::CollapsingHeader("Shadow Settings", ImGuiTreeNodeFlags_DefaultOpen)) {
            auto& sun = scene_.sun();
            bool sh_changed = false;
            sh_changed |= ImGui::Checkbox("Cast Shadows", &sun.cast_shadows);
            static const char* kResLabels[] = {"1024 x 1024", "2048 x 2048", "4096 x 4096"};
            static constexpr std::uint32_t kResValues[] = {1024u, 2048u, 4096u};
            int res_idx = (sun.shadow_resolution <= 1024u) ? 0 : (sun.shadow_resolution <= 2048u ? 1 : 2);
            if (ImGui::Combo("Resolution", &res_idx, kResLabels, 3)) {
                sun.shadow_resolution = kResValues[res_idx];
                shadow_pass_.resize(static_cast<int>(sun.shadow_resolution));
                sh_changed = true;
            }
            sh_changed |= ImGui::SliderFloat("Shadow Radius", &sun.shadow_radius, 30.0f, 300.0f, "%.0f m");
            sh_changed |= ImGui::SliderFloat("Bias", &sun.shadow_bias, 0.0001f, 0.0100f, "%.5f");
            if (sh_changed) {
                mark_scene_dirty();
            }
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
            bool terrain_changed = false;
            int quality_idx = static_cast<int>(ts.quality);
            if (ImGui::Combo("Quality", &quality_idx, kQualityItems, 4)) {
                ts.quality = static_cast<rhi::QualityPreset>(quality_idx);
                terrain_changed = true;
            }
            terrain_changed |= ImGui::DragFloat("World Size", &ts.world_size, 2.0f, 64.0f, 1024.0f, "%.0f m");
            terrain_changed |= ImGui::SliderFloat("Max Height", &ts.max_height, 4.0f, 140.0f, "%.1f m");

            const std::uint32_t seed_step = 1u;
            terrain_changed |= ImGui::InputScalar("Seed", ImGuiDataType_U32, &ts.seed, &seed_step);
            int octaves_i = static_cast<int>(ts.octaves);
            if (ImGui::SliderInt("Octaves", &octaves_i, 1, 8)) {
                ts.octaves = static_cast<std::uint32_t>(octaves_i);
                terrain_changed = true;
            }
            if (terrain_changed) {
                mark_scene_dirty();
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
                mark_scene_dirty();
            }

            if (ImGui::Button("1K")) {
                sw.entity_count = 1000u;
                respawn_swarm();
                mark_scene_dirty();
            }
            ImGui::SameLine();
            if (ImGui::Button("5K")) {
                sw.entity_count = 5000u;
                respawn_swarm();
                mark_scene_dirty();
            }
            ImGui::SameLine();
            if (ImGui::Button("10K")) {
                sw.entity_count = 10000u;
                respawn_swarm();
                mark_scene_dirty();
            }
            ImGui::SameLine();
            if (ImGui::Button("Respawn")) {
                respawn_swarm();
            }

            if (ImGui::Checkbox("Frustum Culling", &sw.frustum_culling)) {
                mark_scene_dirty();
            }
            if (ImGui::SliderFloat("Simulation Speed", &sw.sim_speed, 0.0f, 3.0f, "%.2fx")) {
                mark_scene_dirty();
            }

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
                if (assign_node_model(*node, node->asset_path)) {
                    mark_scene_dirty();
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Clear Model")) {
                assign_node_model(*node, "");
                mark_scene_dirty();
            }

            bool mat_changed = false;
            mat_changed |= ImGui::ColorEdit3("Albedo Tint", &node->albedo_tint.x);
            mat_changed |= ImGui::SliderFloat("Metallic Scale", &node->metallic_scale, 0.0f, 2.0f, "%.2f");
            mat_changed |= ImGui::SliderFloat("Roughness Scale", &node->roughness_scale, 0.05f, 2.0f, "%.2f");
            mat_changed |= ImGui::Checkbox("Cast Shadows", &node->cast_shadows);
            if (mat_changed) {
                mark_scene_dirty();
            }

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

    if (node->type == scene::NodeType::CharacterBody3D) {
        if (ImGui::CollapsingHeader("Character Physics", ImGuiTreeNodeFlags_DefaultOpen)) {
            auto& ch = node->character;
            bool ch_changed = false;
            ch_changed |= ImGui::SliderFloat("Capsule Radius", &ch.capsule_radius, 0.25f, 1.25f, "%.2f m");
            ch_changed |= ImGui::SliderFloat("Capsule Height", &ch.capsule_height, 1.00f, 3.20f, "%.2f m");
            ch_changed |= ImGui::SliderFloat("Move Speed", &ch.move_speed, 1.5f, 20.0f, "%.1f m/s");
            ch_changed |= ImGui::SliderFloat("Sprint Speed", &ch.sprint_speed, 3.0f, 30.0f, "%.1f m/s");
            ch_changed |= ImGui::SliderFloat("Jump Velocity", &ch.jump_velocity, 2.0f, 20.0f, "%.1f m/s");
            ch_changed |= ImGui::SliderFloat("Gravity", &ch.gravity, 5.0f, 45.0f, "%.1f m/s^2");
            ch_changed |= ImGui::SliderFloat("Max Slope", &ch.max_slope_deg, 15.0f, 75.0f, "%.0f deg");
            if (ImGui::Button("Ground To Terrain")) {
                const float gh = sample_scene_terrain_height(
                    scene_, node->transform.position.x, node->transform.position.z);
                node->transform.position.y = gh;
                node->character_state.position[0] = node->transform.position.x;
                node->character_state.position[1] = gh;
                node->character_state.position[2] = node->transform.position.z;
                node->character_state.velocity[0] = 0.0f;
                node->character_state.velocity[1] = 0.0f;
                node->character_state.velocity[2] = 0.0f;
                node->character_state.is_grounded = 1u;
                node->character_state.on_steep_slope = 0u;
                ch_changed = true;
            }
            if (ch_changed) {
                mark_scene_dirty();
            }
            ImGui::TextColored(
                theme::kTextMuted,
                "Grounded: %s  |  Steep: %s  |  Vel: (%.1f, %.1f, %.1f)",
                node->character_state.is_grounded != 0 ? "Yes" : "No",
                node->character_state.on_steep_slope != 0 ? "Yes" : "No",
                node->character_state.velocity[0],
                node->character_state.velocity[1],
                node->character_state.velocity[2]);
        }

        if (ImGui::CollapsingHeader("Spring-Arm Follow Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
            auto& ch = node->character;
            bool cam_arm_changed = false;
            cam_arm_changed |= ImGui::Checkbox("Follow In Play Mode", &ch.follow_camera);
            cam_arm_changed |= ImGui::SliderFloat("Arm Length", &ch.arm_length, 2.0f, 18.0f, "%.1f m");
            cam_arm_changed |= ImGui::SliderFloat("Pivot Height", &ch.pivot_height, 0.5f, 3.0f, "%.2f m");
            cam_arm_changed |= ImGui::SliderFloat("Shoulder Offset", &ch.shoulder_offset, -1.5f, 1.5f, "%.2f m");
            cam_arm_changed |= ImGui::SliderFloat("Camera Lag Speed", &ch.lag_speed, 1.0f, 24.0f, "%.1f");
            if (cam_arm_changed) {
                mark_scene_dirty();
            }
        }

        if (ImGui::CollapsingHeader("Character Appearance", ImGuiTreeNodeFlags_DefaultOpen)) {
            bool app_changed = false;
            app_changed |= ImGui::ColorEdit3("Albedo Tint", &node->albedo_tint.x);
            app_changed |= ImGui::Checkbox("Cast Shadows", &node->cast_shadows);
            if (app_changed) {
                mark_scene_dirty();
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
    if (physics_world_ && colliders_dirty_) {
        sync_physics_colliders();
    }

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
            const auto& ts = scene_.terrain();
            const auto& sw = scene_.swarm();
            const scene::SceneNode* swarm_node = scene_.find_node(scene_.swarm_node_id());
            const bool swarm_active = !swarm_node || swarm_node->active;
            if (swarm_active && ecs_world_) {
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

            if (physics_world_) {
                const scene::SceneNode* follow_target = find_follow_character();
                if (!follow_target && follow_camera_active_) {
                    follow_camera_active_ = false;
                }

                const float yaw_rad = glm::radians(follow_yaw_deg_);
                const glm::vec3 flat_fwd{std::cos(yaw_rad), 0.0f, std::sin(yaw_rad)};
                const glm::vec3 flat_right = glm::normalize(glm::cross(flat_fwd, glm::vec3{0.0f, 1.0f, 0.0f}));

                const float raw_fwd = has_test_char_input_ ? test_char_fwd_ : play_input_fwd_;
                const float raw_right = has_test_char_input_ ? test_char_right_ : play_input_right_;
                const bool raw_sprint = has_test_char_input_ ? test_char_sprint_ : play_input_sprint_;
                const bool raw_jump = has_test_char_input_ ? test_char_jump_ : play_input_jump_;

                glm::vec3 wish_dir = flat_fwd * raw_fwd + flat_right * raw_right;
                const float wish_len_sq = glm::dot(wish_dir, wish_dir);
                if (wish_len_sq > 1e-6f) {
                    wish_dir *= (1.0f / std::sqrt(wish_len_sq));
                }

                for (scene::SceneNode& node : scene_.nodes()) {
                    if (!node.active || node.type != scene::NodeType::CharacterBody3D) {
                        continue;
                    }
                    const bool is_controlled =
                        (follow_target && node.id == follow_target->id) ||
                        (!follow_target && node.id == scene_.player_node_id());

                    IrigeCharacterInput char_in{};
                    if (is_controlled) {
                        char_in.move_dir_xz[0] = wish_dir.x;
                        char_in.move_dir_xz[1] = wish_dir.z;
                        char_in.jump_pressed = raw_jump ? 1u : 0u;
                        char_in.sprint = raw_sprint ? 1u : 0u;
                    }
                    char_in.dt = fdt;
                    char_in.move_speed = node.character.move_speed;
                    char_in.sprint_speed = node.character.sprint_speed;
                    char_in.jump_velocity = node.character.jump_velocity;
                    char_in.gravity = node.character.gravity;
                    char_in.max_slope_deg = node.character.max_slope_deg;
                    char_in.capsule_radius = node.character.capsule_radius;
                    char_in.capsule_height = node.character.capsule_height;
                    char_in.terrain_world_size = ts.world_size;
                    char_in.terrain_max_height = ts.max_height;
                    char_in.terrain_seed = ts.seed;
                    char_in.terrain_octaves = ts.octaves;

                    node.character_state.position[0] = node.transform.position.x;
                    node.character_state.position[1] = node.transform.position.y;
                    node.character_state.position[2] = node.transform.position.z;

                    irige_physics_step_character(physics_world_, &char_in, &node.character_state);

                    node.transform.position = glm::vec3{
                        node.character_state.position[0],
                        node.character_state.position[1],
                        node.character_state.position[2],
                    };

                    if (is_controlled && wish_len_sq > 1e-4f) {
                        const float target_yaw = glm::degrees(std::atan2(wish_dir.x, wish_dir.z));
                        float diff = std::fmod(target_yaw - node.transform.rotation_deg.y, 360.0f);
                        if (diff > 180.0f) {
                            diff -= 360.0f;
                        } else if (diff < -180.0f) {
                            diff += 360.0f;
                        }
                        const float rot_alpha = 1.0f - std::exp(-12.0f * fdt);
                        node.transform.rotation_deg.y += diff * rot_alpha;
                    }
                }

                play_input_jump_ = false;
                if (has_test_char_input_) {
                    test_char_jump_ = false;
                }

                if (follow_camera_active_ && follow_target) {
                    update_follow_camera_transform(*follow_target, fdt, false);
                    scene_.sync_from_camera(camera_);
                }
            }
        }
    }
}

void EditorApp::draw_viewport_panel_and_render(
    core::LinearArena& frame_arena,
    core::FrameTimer& timer,
    double frame_dt) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    const bool vp_open = ImGui::Begin("3D Viewport");
    ImGui::PopStyleVar();

    if (!vp_open) {
        viewport_looking_ = false;
        lmb_press_in_viewport_ = false;
        focus_anim_active_ = false;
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
    const bool gizmo_blocking_nav = ImGuizmo::IsOver() || ImGuizmo::IsUsing();

    if (canvas_hovered && !ImGui::IsAnyItemActive() && !gizmo_blocking_nav &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        viewport_looking_ = true;
        focus_anim_active_ = false;
        ImGui::SetWindowFocus();
    }
    if (viewport_looking_ && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
        viewport_looking_ = false;
    }

    if (focus_anim_active_) {
        focus_elapsed_ += static_cast<float>(frame_dt);
        constexpr float kFocusDuration = 0.22f;
        const float raw_t = std::clamp(focus_elapsed_ / kFocusDuration, 0.0f, 1.0f);
        const float smooth_t = raw_t * raw_t * (3.0f - 2.0f * raw_t);
        camera_.position = glm::mix(focus_start_pos_, focus_target_pos_, smooth_t);
        camera_.yaw_deg = focus_start_yaw_ + (focus_target_yaw_ - focus_start_yaw_) * smooth_t;
        camera_.pitch_deg = focus_start_pitch_ + (focus_target_pitch_ - focus_start_pitch_) * smooth_t;
        scene_.sync_from_camera(camera_);
        if (raw_t >= 1.0f) {
            focus_anim_active_ = false;
        }
    }

    const bool playing_follow = (sim_state_ == SimulationState::Playing && follow_camera_active_);
    bool follow_orbit_moved = false;

    if (viewport_looking_) {
        const ImVec2 delta = io.MouseDelta;
        if (delta.x != 0.0f || delta.y != 0.0f) {
            if (playing_follow) {
                follow_yaw_deg_ += delta.x * camera_.mouse_sensitivity;
                follow_pitch_deg_ = std::clamp(
                    follow_pitch_deg_ - delta.y * camera_.mouse_sensitivity,
                    -72.0f,
                    35.0f);
                follow_orbit_moved = true;
            } else {
                camera_.rotate(delta.x, delta.y);
                scene_.sync_from_camera(camera_);
            }
        }
    }

    if (canvas_hovered && !io.WantTextInput && !gizmo_blocking_nav && io.MouseWheel != 0.0f) {
        if (playing_follow) {
            if (scene::SceneNode* follow = find_follow_character()) {
                follow->character.arm_length = std::clamp(
                    follow->character.arm_length - io.MouseWheel * 0.6f,
                    2.0f,
                    18.0f);
                follow_orbit_moved = true;
            }
        } else {
            camera_.adjust_fov(io.MouseWheel);
        }
    }

    if (playing_follow && !io.WantTextInput && !ImGui::IsAnyItemActive() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
        play_input_fwd_ = (glfwGetKey(window_, GLFW_KEY_W) == GLFW_PRESS ? 1.0f : 0.0f)
                        - (glfwGetKey(window_, GLFW_KEY_S) == GLFW_PRESS ? 1.0f : 0.0f);
        play_input_right_ = (glfwGetKey(window_, GLFW_KEY_D) == GLFW_PRESS ? 1.0f : 0.0f)
                          - (glfwGetKey(window_, GLFW_KEY_A) == GLFW_PRESS ? 1.0f : 0.0f);
        play_input_sprint_ = (glfwGetKey(window_, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS);
        if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
            play_input_jump_ = true;
        }
    } else if (playing_follow) {
        play_input_fwd_ = 0.0f;
        play_input_right_ = 0.0f;
        play_input_sprint_ = false;
    }

    const bool viewport_hotkey_ready =
        !playing_follow &&
        (vp_focused || canvas_hovered) &&
        !viewport_looking_ &&
        !ImGui::IsMouseDown(ImGuiMouseButton_Right) &&
        !io.WantTextInput &&
        !io.KeyCtrl &&
        !io.KeyAlt &&
        !ImGui::IsAnyItemActive() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);

    if (viewport_hotkey_ready) {
        if (ImGui::IsKeyPressed(ImGuiKey_W, false)) {
            gizmo_op_ = GizmoOperation::Translate;
        } else if (ImGui::IsKeyPressed(ImGuiKey_E, false)) {
            gizmo_op_ = GizmoOperation::Rotate;
        } else if (ImGui::IsKeyPressed(ImGuiKey_R, false)) {
            gizmo_op_ = GizmoOperation::Scale;
        } else if (ImGui::IsKeyPressed(ImGuiKey_F, false)) {
            frame_selected_node();
        }
    }

    const bool allow_camera_controls =
        !playing_follow &&
        viewport_looking_ &&
        !io.WantTextInput &&
        !ImGui::IsAnyItemActive() &&
        !ImGuizmo::IsUsing();

    step_simulation(timer, allow_camera_controls);

    if (follow_orbit_moved && sim_state_ == SimulationState::Playing && follow_camera_active_) {
        if (const scene::SceneNode* follow = find_follow_character()) {
            update_follow_camera_transform(*follow, 0.0f, false);
            scene_.sync_from_camera(camera_);
        }
    }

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

        // Pack active CharacterBody3D capsules into transient per-frame linear arena
        std::span<IrigeInstanceData> char_color_instances;
        std::span<IrigeInstanceData> char_shadow_instances;
        std::span<rhi::DrawElementsIndirectCommand> char_cmd_scratch;
        std::size_t char_color_count = 0u;
        std::size_t char_shadow_count = 0u;
        if (instanced_pass_.is_valid() && mesh_library_.is_valid()) {
            std::size_t max_chars = 0u;
            for (const auto& node : scene_.nodes()) {
                if (node.active && node.type == scene::NodeType::CharacterBody3D) {
                    ++max_chars;
                }
            }
            if (max_chars > 0u) {
                char_color_instances = frame_arena.alloc_array<IrigeInstanceData>(max_chars);
                char_shadow_instances = frame_arena.alloc_array<IrigeInstanceData>(max_chars);
                char_cmd_scratch = frame_arena.alloc_array<rhi::DrawElementsIndirectCommand>(
                    rhi::InstancedPass::kMeshBuckets);
                for (const auto& node : scene_.nodes()) {
                    if (!node.active || node.type != scene::NodeType::CharacterBody3D) {
                        continue;
                    }
                    const float rad_scale = std::max(node.character.capsule_radius, 0.1f) / 0.46f;
                    const float h_scale = std::max(node.character.capsule_height, 0.4f) * 0.5f;
                    const glm::mat4 inst_mat = glm::scale(
                        scene_.world_matrix(node.id),
                        glm::vec3{rad_scale, h_scale, rad_scale});

                    IrigeInstanceData payload{};
                    std::memcpy(payload.model, glm::value_ptr(inst_mat), sizeof(payload.model));
                    payload.color_roughness[0] = node.albedo_tint.r;
                    payload.color_roughness[1] = node.albedo_tint.g;
                    payload.color_roughness[2] = node.albedo_tint.b;
                    payload.color_roughness[3] = std::clamp(node.roughness_scale, 0.05f, 1.0f);

                    if (char_color_count < char_color_instances.size()) {
                        char_color_instances[char_color_count++] = payload;
                    }
                    if (node.cast_shadows && char_shadow_count < char_shadow_instances.size()) {
                        char_shadow_instances[char_shadow_count++] = payload;
                    }
                }
            }
        }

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
                if (char_shadow_count > 0u && !char_cmd_scratch.empty()) {
                    draw_calls += shadow_pass_.draw_instanced_submesh(
                        instanced_pass_,
                        mesh_library_,
                        0u,
                        std::span<const IrigeInstanceData>{char_shadow_instances.data(), char_shadow_count},
                        char_cmd_scratch);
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
        if (char_color_count > 0u && !char_cmd_scratch.empty()) {
            draw_calls += instanced_pass_.render_submesh(
                frame,
                mesh_library_,
                0u,
                std::span<const IrigeInstanceData>{char_color_instances.data(), char_color_count},
                char_cmd_scratch);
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

    // 3D Transform Gizmo (ImGuizmo) when a transformable node is selected in Edit mode
    if (viewport_fbo_.is_valid() &&
        sim_state_ == SimulationState::Stopped &&
        !viewport_looking_ &&
        selected_node_id_ != scene::kInvalidNodeId &&
        selected_node_id_ != scene_.root_id() &&
        selected_node_id_ != scene_.camera_node_id()) {
        if (scene::SceneNode* sel_node = scene_.find_node(selected_node_id_)) {
            glm::mat4 world_mat = scene_.world_matrix(sel_node->id);
            const glm::vec3 obj_pos{world_mat[3]};
            if (glm::length(obj_pos - camera_.position) > 0.25f) {
                const float vp_aspect = static_cast<float>(viewport_fbo_.width()) /
                                        static_cast<float>(std::max(1, viewport_fbo_.height()));
                const glm::mat4 cam_view = camera_.view_matrix();
                const glm::mat4 cam_proj = camera_.projection_matrix(vp_aspect);

                ImGuizmo::SetOrthographic(false);
                ImGuizmo::SetDrawlist(dl);
                ImGuizmo::SetRect(rect_min.x, rect_min.y, img_size.x, img_size.y);

                ImGuizmo::OPERATION gz_op = ImGuizmo::TRANSLATE;
                float snap_vals[3]{1.0f, 1.0f, 1.0f};
                if (gizmo_op_ == GizmoOperation::Rotate) {
                    gz_op = ImGuizmo::ROTATE;
                    snap_vals[0] = 15.0f;
                    snap_vals[1] = 15.0f;
                    snap_vals[2] = 15.0f;
                } else if (gizmo_op_ == GizmoOperation::Scale) {
                    gz_op = ImGuizmo::SCALE;
                    snap_vals[0] = 0.25f;
                    snap_vals[1] = 0.25f;
                    snap_vals[2] = 0.25f;
                }
                const ImGuizmo::MODE gz_mode = (gizmo_op_ == GizmoOperation::Scale)
                    ? ImGuizmo::LOCAL
                    : (gizmo_world_space_ ? ImGuizmo::WORLD : ImGuizmo::LOCAL);

                if (ImGuizmo::Manipulate(
                        glm::value_ptr(cam_view),
                        glm::value_ptr(cam_proj),
                        gz_op,
                        gz_mode,
                        glm::value_ptr(world_mat),
                        nullptr,
                        gizmo_snap_ ? snap_vals : nullptr)) {
                    const glm::mat4 parent_world = (sel_node->parent_id != scene::kInvalidNodeId)
                        ? scene_.world_matrix(sel_node->parent_id)
                        : glm::mat4{1.0f};
                    const float pdet = glm::determinant(parent_world);
                    const glm::mat4 local_mat = (std::abs(pdet) > 1e-6f)
                        ? (glm::inverse(parent_world) * world_mat)
                        : world_mat;
                    const scene::Transform decomp = scene::Transform::from_matrix(local_mat);
                    if (gizmo_op_ == GizmoOperation::Translate) {
                        sel_node->transform.position = decomp.position;
                    } else if (gizmo_op_ == GizmoOperation::Rotate) {
                        sel_node->transform.rotation_deg = decomp.rotation_deg;
                    } else {
                        sel_node->transform.scale = glm::max(decomp.scale, glm::vec3{0.01f});
                    }
                    if (sel_node->id == scene_.sun_node_id()) {
                        scene_.sync_to_sun_from_node();
                    }
                    if (sel_node->type == scene::NodeType::MeshInstance) {
                        colliders_dirty_ = true;
                    } else if (sel_node->type == scene::NodeType::CharacterBody3D) {
                        sel_node->character_state.position[0] = sel_node->transform.position.x;
                        sel_node->character_state.position[1] = sel_node->transform.position.y;
                        sel_node->character_state.position[2] = sel_node->transform.position.z;
                    }
                    mark_scene_dirty();
                }
            }
        }
    }

    // Left-click viewport raycast picking (only on non-drag click outside ImGuizmo handles)
    const bool allow_pick = !viewport_looking_ && !ImGuizmo::IsOver() && !ImGuizmo::IsUsing();
    if (allow_pick && canvas_hovered && !ImGui::IsAnyItemActive() &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        lmb_press_in_viewport_ = true;
        lmb_press_x_ = io.MousePos.x;
        lmb_press_y_ = io.MousePos.y;
    }
    if (lmb_press_in_viewport_) {
        const float dx = io.MousePos.x - lmb_press_x_;
        const float dy = io.MousePos.y - lmb_press_y_;
        if (dx * dx + dy * dy > 25.0f || !allow_pick) {
            lmb_press_in_viewport_ = false;
        } else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            if (canvas_hovered && allow_pick) {
                const scene::NodeId picked = pick_viewport_point(
                    glm::vec2{io.MousePos.x, io.MousePos.y},
                    glm::vec2{rect_min.x, rect_min.y},
                    glm::vec2{img_size.x, img_size.y});
                if (picked != scene::kInvalidNodeId) {
                    select_node(picked);
                }
            }
            lmb_press_in_viewport_ = false;
        }
    }

    const char* hint = nullptr;
    if (playing_follow) {
        hint = "Play Mode (Third-Person)  |  WASD: Move  |  Shift: Sprint  |  Space: Jump  |  RMB: Orbit  |  Wheel: Zoom";
    } else if (viewport_looking_) {
        hint = "Looking (RMB)  |  WASD / Q / E Fly  |  Shift: Sprint";
    } else {
        hint = "RMB + WASD/Q/E: Fly  |  LMB: Pick  |  W/E/R: Gizmo  |  F: Frame";
    }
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
    if (ImGui::Button("Scenes")) {
        const std::filesystem::path proj_scenes = project_root_ / "scenes";
        const std::filesystem::path proj_asset_scenes = project_root_ / "assets" / "scenes";
        const std::filesystem::path eng_scenes = engine_root_ / "assets" / "scenes";
        std::error_code ec;
        if (std::filesystem::exists(proj_scenes, ec)) {
            browser_dir_ = proj_scenes;
        } else if (std::filesystem::exists(proj_asset_scenes, ec)) {
            browser_dir_ = proj_asset_scenes;
        } else {
            browser_dir_ = eng_scenes;
        }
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
    const bool has_selected_scene =
        has_valid_sel && browser_entries_[static_cast<std::size_t>(selected_browser_index_)].is_scene_file;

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
            mark_scene_dirty();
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
    ImGui::SameLine();
    ImGui::BeginDisabled(!has_selected_scene);
    if (ImGui::Button("Open Scene")) {
        const auto& entry = browser_entries_[static_cast<std::size_t>(selected_browser_index_)];
        load_scene(entry.full_path);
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
            std::snprintf(row_label, sizeof(row_label), "[DIR]   %s", entry.name);
        } else if (entry.is_script_library) {
            std::snprintf(row_label, sizeof(row_label), "[LIB]   %s  (%.1f KB)",
                          entry.name, static_cast<double>(entry.size_bytes) / 1024.0);
        } else if (entry.is_model_asset) {
            std::snprintf(row_label, sizeof(row_label), "[GLTF]  %s  (%.1f KB)",
                          entry.name, static_cast<double>(entry.size_bytes) / 1024.0);
        } else if (entry.is_scene_file) {
            std::snprintf(row_label, sizeof(row_label), "[SCENE] %s  (%.1f KB)",
                          entry.name, static_cast<double>(entry.size_bytes) / 1024.0);
        } else {
            std::snprintf(row_label, sizeof(row_label), "        %s  (%.1f KB)",
                          entry.name, static_cast<double>(entry.size_bytes) / 1024.0);
        }

        const bool pushed_color =
            entry.is_directory || entry.is_script_library || entry.is_model_asset || entry.is_scene_file;
        if (entry.is_directory) {
            ImGui::PushStyleColor(ImGuiCol_Text, theme::kAccentBlueHover);
        } else if (entry.is_script_library || entry.is_scene_file) {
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
                        mark_scene_dirty();
                    }
                } else if (entry.is_model_asset) {
                    spawn_or_assign_model_from_browser(entry.full_path);
                } else if (entry.is_scene_file) {
                    load_scene(entry.full_path);
                    break;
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
    ImGuizmo::BeginFrame();

    const ImGuiIO& io = ImGui::GetIO();
    const bool ctrl_held =
        (glfwGetKey(window_, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS) ||
        (glfwGetKey(window_, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS);

    // Ctrl+Q closes editor cleanly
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

        ImGui::Render();
        int fb_w = 1;
        int fb_h = 1;
        glfwGetFramebufferSize(window_, &fb_w, &fb_h);
        renderer_->begin_backbuffer_pass(fb_w, fb_h);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window_);
        return;
    }

    // Esc exits viewport mouse-look
    if (glfwGetKey(window_, GLFW_KEY_ESCAPE) == GLFW_PRESS && viewport_looking_) {
        viewport_looking_ = false;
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

    const bool f1 = !io.WantTextInput && (glfwGetKey(window_, GLFW_KEY_F1) == GLFW_PRESS);
    if (f1 && !prev_f1_) {
        set_wireframe(!wireframe_);
    }
    prev_f1_ = f1;

    draw_main_menu_bar();
    draw_dockspace();
    draw_scene_tree_panel();
    draw_inspector_panel();

    if (terrain_dirty_) {
        regenerate_terrain(true);
    }

    draw_viewport_panel_and_render(frame_arena, timer, dt);
    draw_asset_browser_panel();
    draw_output_console_panel();
    draw_top_toolbar(frame_arena, timer);
    draw_scene_file_modals();

    ImGui::Render();

    int fb_w = 1;
    int fb_h = 1;
    glfwGetFramebufferSize(window_, &fb_w, &fb_h);
    renderer_->begin_backbuffer_pass(fb_w, fb_h);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

    glfwSwapBuffers(window_);
}

}  // namespace irige::editor
