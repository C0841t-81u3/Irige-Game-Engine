#include "runtime/engine_runtime.hpp"

#include <algorithm>
#include <cmath>

namespace irige::runtime {

void EngineRuntime::sync_physics_colliders() noexcept {
    if (!physics_world_) {
        colliders_dirty_ = false;
        return;
    }
    irige_physics_clear_colliders(physics_world_);

    for (const scene::SceneNode& node : scene_.nodes()) {
        if (!node.active || node.type != scene::NodeType::MeshInstance) {
            continue;
        }
        const scene::LocalBounds bounds = lookup_node_bounds(node);
        if (!bounds.valid) {
            continue;
        }

        const glm::mat4 world_m = scene_.world_matrix(node.id);
        const glm::vec3 local_center = (bounds.min + bounds.max) * 0.5f;
        const glm::vec3 local_half = glm::max((bounds.max - bounds.min) * 0.5f, glm::vec3{0.02f});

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

scene::SceneNode* EngineRuntime::find_follow_character() noexcept {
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

const scene::SceneNode* EngineRuntime::find_follow_character() const noexcept {
    if (const scene::SceneNode* p = scene_.find_node(scene_.player_node_id())) {
        if (p->active && p->type == scene::NodeType::CharacterBody3D && p->character.follow_camera) {
            return p;
        }
    }
    for (const scene::SceneNode& node : scene_.nodes()) {
        if (node.active && node.type == scene::NodeType::CharacterBody3D && node.character.follow_camera) {
            return &node;
        }
    }
    return nullptr;
}

void EngineRuntime::update_follow_camera_transform(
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
    const float ground_under_cam = sample_terrain_height(cam_pos.x, cam_pos.z) + 0.35f;
    if (cam_pos.y < ground_under_cam) {
        cam_pos.y = ground_under_cam;
    }

    camera_.position = cam_pos;
    camera_.yaw_deg = follow_yaw_deg_;
    camera_.pitch_deg = follow_pitch_deg_;
}

void EngineRuntime::orbit_follow_camera(float delta_yaw_deg, float delta_pitch_deg) noexcept {
    follow_yaw_deg_ += delta_yaw_deg;
    follow_pitch_deg_ = std::clamp(follow_pitch_deg_ - delta_pitch_deg, -72.0f, 35.0f);
}

void EngineRuntime::set_play_character_input(
    float forward,
    float right,
    bool sprint,
    bool jump_pressed) noexcept {
    play_input_fwd_ = forward;
    play_input_right_ = right;
    play_input_sprint_ = sprint;
    if (jump_pressed) {
        play_input_jump_ = true;
    }
}

void EngineRuntime::set_character_test_input(
    float forward,
    float right,
    bool sprint,
    bool jump) noexcept {
    has_test_char_input_ = true;
    test_char_fwd_ = forward;
    test_char_right_ = right;
    test_char_sprint_ = sprint;
    test_char_jump_ = jump;
}

void EngineRuntime::step_characters_fixed(float fdt, core::FrameProfiler* profiler) noexcept {
    if (!physics_world_) {
        return;
    }
    core::ScopedProfilePass phys_scope(profiler, core::ProfilePass::Physics);
    const auto& ts = scene_.terrain();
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

void EngineRuntime::step(
    core::FrameTimer& timer,
    const RuntimeControlInput& ctrl,
    core::FrameProfiler* profiler) {
    if (physics_world_ && colliders_dirty_) {
        sync_physics_colliders();
    }
    sync_terrain_heightmaps();

    while (timer.consume_fixed_step()) {
        const float fdt = static_cast<float>(timer.fixed_dt());

        if (ctrl.allow_fly_camera) {
            const bool moving = (ctrl.fly_forward != 0.0f || ctrl.fly_right != 0.0f || ctrl.fly_up != 0.0f);
            camera_.move(ctrl.fly_forward, ctrl.fly_right, ctrl.fly_up, fdt, ctrl.fly_sprint);

            if (moving && camera_.clamp_to_terrain) {
                const float ground_y = sample_terrain_height(camera_.position.x, camera_.position.z);
                if (camera_.position.y < ground_y + 2.2f) {
                    camera_.position.y = ground_y + 2.2f;
                }
            }
            if (moving) {
                scene_.sync_from_camera(camera_);
            }

            if (ctrl.sun_azimuth_delta_dir != 0.0f) {
                api_set_sun_angle(this, scene_.sun().azimuth_rad + ctrl.sun_azimuth_delta_dir * 0.7f * fdt);
            }
        }

        if (sim_state_ == SimulationState::Playing) {
            const auto& ts = scene_.terrain();
            const auto& sw = scene_.swarm();
            const scene::SceneNode* swarm_node = scene_.find_node(scene_.swarm_node_id());
            const bool swarm_active = !swarm_node || swarm_node->active;

            if (swarm_active && ecs_world_) {
                core::ScopedProfilePass ecs_scope(profiler, core::ProfilePass::EcsStep);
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
            step_characters_fixed(fdt, profiler);
        }

        if (sim_state_ != SimulationState::Paused) {
            step_animations(fdt, profiler);
        }
    }

    {
        core::ScopedProfilePass audio_scope(profiler, core::ProfilePass::Audio);
        audio_engine_.update(
            scene_,
            camera_.position,
            camera_.forward(),
            glm::vec3{0.0f, 1.0f, 0.0f});
    }
}

}  // namespace irige::runtime
