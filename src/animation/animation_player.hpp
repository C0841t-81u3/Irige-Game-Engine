#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "assets/skeleton.hpp"

namespace irige::animation {

struct JointTrs {
    glm::vec3 translation{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};
};

/// UI-free, zero-allocation skeletal keyframe & crossfade pose evaluator.
class AnimationPlayer {
public:
    AnimationPlayer() noexcept;

    void reset_to_bind(const assets::Skeleton* skeleton) noexcept;
    void play_clip(int clip_index, bool reset_time = true) noexcept;
    void crossfade_to(int target_clip, float blend_duration_sec) noexcept;

    void set_playing(bool playing) noexcept { playing_ = playing; }
    void set_looping(bool looping) noexcept { looping_ = looping; }
    void set_playback_speed(float speed) noexcept;
    void set_time(const assets::Skeleton* skeleton, float time_sec) noexcept;

    /// Advances active clip(s) and crossfade weight by `dt`, evaluating bone skinning matrices.
    void step(const assets::Skeleton* skeleton, float dt) noexcept;

    /// Evaluates current pose (including active crossfade) without advancing time.
    void evaluate_pose(const assets::Skeleton* skeleton) noexcept;

    [[nodiscard]] int current_clip() const noexcept { return current_clip_; }
    [[nodiscard]] int previous_clip() const noexcept { return prev_clip_; }
    [[nodiscard]] float current_time() const noexcept { return current_time_; }
    [[nodiscard]] bool is_playing() const noexcept { return playing_; }
    [[nodiscard]] bool is_looping() const noexcept { return looping_; }
    [[nodiscard]] float playback_speed() const noexcept { return playback_speed_; }
    [[nodiscard]] bool is_blending() const noexcept {
        return prev_clip_ >= 0 && blend_duration_ > 1e-5f && blend_elapsed_ < blend_duration_;
    }
    [[nodiscard]] float blend_alpha() const noexcept;
    [[nodiscard]] std::size_t active_bone_count() const noexcept { return active_bones_; }

    [[nodiscard]] std::span<const glm::mat4> skin_matrices() const noexcept {
        return {skin_matrices_.data(), active_bones_};
    }

private:
    std::array<JointTrs, assets::kMaxBones> pose_a_{};
    std::array<JointTrs, assets::kMaxBones> pose_b_{};
    std::array<glm::mat4, assets::kMaxBones> global_mats_{};
    std::array<glm::mat4, assets::kMaxBones> skin_matrices_{};

    std::size_t active_bones_{0};
    int current_clip_{0};
    float current_time_{0.0f};
    int prev_clip_{-1};
    float prev_time_{0.0f};
    float blend_elapsed_{0.0f};
    float blend_duration_{0.0f};

    bool playing_{true};
    bool looping_{true};
    float playback_speed_{1.0f};
};

}  // namespace irige::animation
