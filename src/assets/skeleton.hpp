#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace irige::assets {

inline constexpr std::size_t kMaxBones = 128;

enum class InterpolationMode : std::uint8_t {
    Linear = 0,
    Step = 1,
};

struct Vec3Key {
    float time{0.0f};
    glm::vec3 value{0.0f};
};

struct QuatKey {
    float time{0.0f};
    glm::quat value{1.0f, 0.0f, 0.0f, 0.0f};
};

struct JointChannel {
    std::vector<Vec3Key> translation_keys{};
    InterpolationMode translation_interp{InterpolationMode::Linear};

    std::vector<QuatKey> rotation_keys{};
    InterpolationMode rotation_interp{InterpolationMode::Linear};

    std::vector<Vec3Key> scale_keys{};
    InterpolationMode scale_interp{InterpolationMode::Linear};
};

struct AnimationClip {
    char name[64]{};
    float duration{0.0f};
    std::vector<JointChannel> channels{};
};

struct BoneJoint {
    char name[64]{};
    int parent_index{-1};
    glm::vec3 bind_translation{0.0f};
    glm::quat bind_rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 bind_scale{1.0f};
    glm::mat4 inverse_bind_matrix{1.0f};
};

/// Immutable glTF 2.0 skeleton hierarchy (topological parent-before-child) and animation clips.
struct Skeleton {
    std::vector<BoneJoint> joints{};
    std::vector<AnimationClip> clips{};

    [[nodiscard]] bool empty() const noexcept { return joints.empty(); }
    [[nodiscard]] std::size_t bone_count() const noexcept { return joints.size(); }

    void clear() noexcept {
        joints.clear();
        clips.clear();
    }

    [[nodiscard]] int find_joint(std::string_view name) const noexcept {
        for (std::size_t i = 0; i < joints.size(); ++i) {
            if (std::string_view(joints[i].name) == name) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    [[nodiscard]] int find_clip(std::string_view name) const noexcept {
        for (std::size_t i = 0; i < clips.size(); ++i) {
            if (std::string_view(clips[i].name) == name) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    static void copy_label(char (&dst)[64], std::string_view src) noexcept {
        const std::size_t n = std::min(src.size(), std::size_t{63});
        if (n > 0) {
            std::memcpy(dst, src.data(), n);
        }
        dst[n] = '\0';
    }
};

}  // namespace irige::assets
