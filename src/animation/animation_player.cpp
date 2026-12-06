#include "animation/animation_player.hpp"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

namespace irige::animation {

namespace {

float wrap_or_clamp_time(float time_sec, float duration, bool looping, bool& out_finished) noexcept {
    out_finished = false;
    if (!std::isfinite(time_sec) || time_sec < 0.0f) {
        time_sec = 0.0f;
    }
    if (duration <= 1e-6f) {
        return 0.0f;
    }
    if (looping) {
        float wrapped = std::fmod(time_sec, duration);
        if (wrapped < 0.0f) {
            wrapped += duration;
        }
        return wrapped;
    }
    if (time_sec >= duration) {
        out_finished = true;
        return duration;
    }
    return time_sec;
}

glm::quat safe_normalize_quat(const glm::quat& q) noexcept {
    const float len_sq = glm::dot(q, q);
    if (!std::isfinite(len_sq) || len_sq <= 1e-8f) {
        return glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
    }
    return glm::normalize(q);
}

glm::quat slerp_shortest(const glm::quat& a, glm::quat b, float t) noexcept {
    if (glm::dot(a, b) < 0.0f) {
        b = -b;
    }
    return safe_normalize_quat(glm::slerp(a, b, std::clamp(t, 0.0f, 1.0f)));
}

glm::vec3 sample_vec3_track(
    const std::vector<assets::Vec3Key>& keys,
    assets::InterpolationMode interp,
    float time_sec,
    const glm::vec3& fallback) noexcept {
    if (keys.empty()) {
        return fallback;
    }
    if (keys.size() == 1 || time_sec <= keys.front().time) {
        return keys.front().value;
    }
    if (time_sec >= keys.back().time) {
        return keys.back().value;
    }

    // Upper-bound search over sorted keyframes (zero allocation)
    const auto it = std::upper_bound(
        keys.begin(), keys.end(), time_sec,
        [](float t, const assets::Vec3Key& key) { return t < key.time; });
    const std::size_t idx1 = static_cast<std::size_t>(std::distance(keys.begin(), it));
    const std::size_t idx0 = (idx1 > 0) ? (idx1 - 1u) : 0u;
    const auto& k0 = keys[idx0];
    const auto& k1 = keys[idx1];

    if (interp == assets::InterpolationMode::Step) {
        return k0.value;
    }
    const float span = k1.time - k0.time;
    const float u = (span > 1e-6f) ? std::clamp((time_sec - k0.time) / span, 0.0f, 1.0f) : 0.0f;
    return glm::mix(k0.value, k1.value, u);
}

glm::quat sample_quat_track(
    const std::vector<assets::QuatKey>& keys,
    assets::InterpolationMode interp,
    float time_sec,
    const glm::quat& fallback) noexcept {
    if (keys.empty()) {
        return fallback;
    }
    if (keys.size() == 1 || time_sec <= keys.front().time) {
        return keys.front().value;
    }
    if (time_sec >= keys.back().time) {
        return keys.back().value;
    }

    const auto it = std::upper_bound(
        keys.begin(), keys.end(), time_sec,
        [](float t, const assets::QuatKey& key) { return t < key.time; });
    const std::size_t idx1 = static_cast<std::size_t>(std::distance(keys.begin(), it));
    const std::size_t idx0 = (idx1 > 0) ? (idx1 - 1u) : 0u;
    const auto& k0 = keys[idx0];
    const auto& k1 = keys[idx1];

    if (interp == assets::InterpolationMode::Step) {
        return k0.value;
    }
    const float span = k1.time - k0.time;
    const float u = (span > 1e-6f) ? std::clamp((time_sec - k0.time) / span, 0.0f, 1.0f) : 0.0f;
    return slerp_shortest(k0.value, k1.value, u);
}

void evaluate_clip_trs(
    const assets::Skeleton& skeleton,
    int clip_index,
    float time_sec,
    std::array<JointTrs, assets::kMaxBones>& out_pose) noexcept {
    const std::size_t n = std::min(skeleton.joints.size(), assets::kMaxBones);
    const assets::AnimationClip* clip =
        (clip_index >= 0 && static_cast<std::size_t>(clip_index) < skeleton.clips.size())
            ? &skeleton.clips[static_cast<std::size_t>(clip_index)]
            : nullptr;

    for (std::size_t i = 0; i < n; ++i) {
        const auto& joint = skeleton.joints[i];
        out_pose[i].translation = joint.bind_translation;
        out_pose[i].rotation = joint.bind_rotation;
        out_pose[i].scale = joint.bind_scale;

        if (clip && i < clip->channels.size()) {
            const auto& ch = clip->channels[i];
            if (!ch.translation_keys.empty()) {
                out_pose[i].translation = sample_vec3_track(
                    ch.translation_keys, ch.translation_interp, time_sec, joint.bind_translation);
            }
            if (!ch.rotation_keys.empty()) {
                out_pose[i].rotation = sample_quat_track(
                    ch.rotation_keys, ch.rotation_interp, time_sec, joint.bind_rotation);
            }
            if (!ch.scale_keys.empty()) {
                out_pose[i].scale = sample_vec3_track(
                    ch.scale_keys, ch.scale_interp, time_sec, joint.bind_scale);
            }
        }
    }
}

glm::mat4 trs_matrix(const JointTrs& trs) noexcept {
    const glm::mat4 t = glm::translate(glm::mat4{1.0f}, trs.translation);
    const glm::mat4 r = glm::mat4_cast(safe_normalize_quat(trs.rotation));
    return glm::scale(t * r, trs.scale);
}

}  // namespace

AnimationPlayer::AnimationPlayer() noexcept {
    global_mats_.fill(glm::mat4{1.0f});
    skin_matrices_.fill(glm::mat4{1.0f});
}

void AnimationPlayer::reset_to_bind(const assets::Skeleton* skeleton) noexcept {
    prev_clip_ = -1;
    prev_time_ = 0.0f;
    blend_elapsed_ = 0.0f;
    blend_duration_ = 0.0f;
    current_time_ = 0.0f;

    if (!skeleton || skeleton->empty()) {
        active_bones_ = 0u;
        skin_matrices_.fill(glm::mat4{1.0f});
        return;
    }

    const std::size_t n = std::min(skeleton->joints.size(), assets::kMaxBones);
    active_bones_ = n;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& joint = skeleton->joints[i];
        pose_a_[i] = JointTrs{joint.bind_translation, joint.bind_rotation, joint.bind_scale};
        pose_b_[i] = pose_a_[i];
    }

    for (std::size_t i = 0; i < n; ++i) {
        const glm::mat4 local = trs_matrix(pose_a_[i]);
        const int p = skeleton->joints[i].parent_index;
        global_mats_[i] = (p >= 0 && static_cast<std::size_t>(p) < i)
            ? (global_mats_[static_cast<std::size_t>(p)] * local)
            : local;
        skin_matrices_[i] = global_mats_[i] * skeleton->joints[i].inverse_bind_matrix;
    }
}

void AnimationPlayer::play_clip(int clip_index, bool reset_time) noexcept {
    current_clip_ = std::max(0, clip_index);
    if (reset_time) {
        current_time_ = 0.0f;
    }
    prev_clip_ = -1;
    prev_time_ = 0.0f;
    blend_elapsed_ = 0.0f;
    blend_duration_ = 0.0f;
}

void AnimationPlayer::crossfade_to(int target_clip, float blend_duration_sec) noexcept {
    const int safe_target = std::max(0, target_clip);
    const float safe_blend = std::isfinite(blend_duration_sec) ? std::clamp(blend_duration_sec, 0.0f, 5.0f) : 0.0f;
    if (safe_target == current_clip_) {
        return;
    }
    if (safe_blend <= 1e-4f) {
        play_clip(safe_target, true);
        return;
    }
    prev_clip_ = current_clip_;
    prev_time_ = current_time_;
    current_clip_ = safe_target;
    current_time_ = 0.0f;
    blend_elapsed_ = 0.0f;
    blend_duration_ = safe_blend;
}

void AnimationPlayer::set_playback_speed(float speed) noexcept {
    playback_speed_ = std::isfinite(speed) ? std::clamp(speed, 0.0f, 8.0f) : 1.0f;
}

void AnimationPlayer::set_time(const assets::Skeleton* skeleton, float time_sec) noexcept {
    current_time_ = (std::isfinite(time_sec) && time_sec >= 0.0f) ? time_sec : 0.0f;
    if (skeleton && !skeleton->clips.empty()) {
        const int safe_clip = std::clamp(current_clip_, 0, static_cast<int>(skeleton->clips.size()) - 1);
        const float dur = skeleton->clips[static_cast<std::size_t>(safe_clip)].duration;
        bool dummy_finished = false;
        current_time_ = wrap_or_clamp_time(current_time_, dur, looping_, dummy_finished);
    }
    evaluate_pose(skeleton);
}

float AnimationPlayer::blend_alpha() const noexcept {
    if (!is_blending()) {
        return 1.0f;
    }
    return std::clamp(blend_elapsed_ / blend_duration_, 0.0f, 1.0f);
}

void AnimationPlayer::step(const assets::Skeleton* skeleton, float dt) noexcept {
    if (!skeleton || skeleton->empty()) {
        active_bones_ = 0u;
        return;
    }

    const float safe_dt = (std::isfinite(dt) && dt > 0.0f) ? dt : 0.0f;
    if (playing_ && safe_dt > 0.0f) {
        const float adv = safe_dt * playback_speed_;
        if (!skeleton->clips.empty()) {
            const int clip_cnt = static_cast<int>(skeleton->clips.size());
            const int cur_idx = std::clamp(current_clip_, 0, clip_cnt - 1);
            const float cur_dur = skeleton->clips[static_cast<std::size_t>(cur_idx)].duration;
            bool finished = false;
            current_time_ = wrap_or_clamp_time(current_time_ + adv, cur_dur, looping_, finished);
            if (finished) {
                playing_ = false;
            }

            if (prev_clip_ >= 0) {
                const int prev_idx = std::clamp(prev_clip_, 0, clip_cnt - 1);
                const float prev_dur = skeleton->clips[static_cast<std::size_t>(prev_idx)].duration;
                bool prev_fin = false;
                prev_time_ = wrap_or_clamp_time(prev_time_ + adv, prev_dur, looping_, prev_fin);
                blend_elapsed_ += safe_dt;
                if (blend_elapsed_ >= blend_duration_) {
                    prev_clip_ = -1;
                    blend_elapsed_ = 0.0f;
                    blend_duration_ = 0.0f;
                }
            }
        }
    }

    evaluate_pose(skeleton);
}

void AnimationPlayer::evaluate_pose(const assets::Skeleton* skeleton) noexcept {
    if (!skeleton || skeleton->empty()) {
        active_bones_ = 0u;
        return;
    }

    const std::size_t n = std::min(skeleton->joints.size(), assets::kMaxBones);
    active_bones_ = n;

    const int clip_cnt = static_cast<int>(skeleton->clips.size());
    const int safe_cur = (clip_cnt > 0) ? std::clamp(current_clip_, 0, clip_cnt - 1) : -1;

    evaluate_clip_trs(*skeleton, safe_cur, current_time_, pose_a_);

    if (is_blending() && clip_cnt > 0) {
        const int safe_prev = std::clamp(prev_clip_, 0, clip_cnt - 1);
        evaluate_clip_trs(*skeleton, safe_prev, prev_time_, pose_b_);
        const float alpha = blend_alpha();
        for (std::size_t i = 0; i < n; ++i) {
            pose_a_[i].translation = glm::mix(pose_b_[i].translation, pose_a_[i].translation, alpha);
            pose_a_[i].rotation = slerp_shortest(pose_b_[i].rotation, pose_a_[i].rotation, alpha);
            pose_a_[i].scale = glm::mix(pose_b_[i].scale, pose_a_[i].scale, alpha);
        }
    }

    for (std::size_t i = 0; i < n; ++i) {
        const glm::mat4 local = trs_matrix(pose_a_[i]);
        const int p = skeleton->joints[i].parent_index;
        global_mats_[i] = (p >= 0 && static_cast<std::size_t>(p) < i)
            ? (global_mats_[static_cast<std::size_t>(p)] * local)
            : local;
        skin_matrices_[i] = global_mats_[i] * skeleton->joints[i].inverse_bind_matrix;
    }
}

}  // namespace irige::animation
