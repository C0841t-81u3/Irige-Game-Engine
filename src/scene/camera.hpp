#pragma once

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace irige::scene {

/// 3D perspective camera with WASD free-fly controls and mouse look.
/// Designed to extend cleanly into a third-person follow or orbit camera in Stage 2.
class Camera {
public:
    glm::vec3 position{0.0f, 38.0f, 90.0f};
    float yaw_deg{-90.0f};
    float pitch_deg{-18.0f};
    float fov_deg{55.0f};
    float move_speed{28.0f};
    float sprint_multiplier{2.6f};
    float mouse_sensitivity{0.11f};
    bool clamp_to_terrain{true};

    void rotate(float delta_x, float delta_y) noexcept {
        yaw_deg += delta_x * mouse_sensitivity;
        pitch_deg = std::clamp(pitch_deg - delta_y * mouse_sensitivity, -85.0f, 85.0f);
    }

    void adjust_fov(float scroll_y) noexcept {
        fov_deg = std::clamp(fov_deg - scroll_y * 3.0f, 25.0f, 90.0f);
    }

    [[nodiscard]] glm::vec3 forward() const noexcept {
        const float yaw = glm::radians(yaw_deg);
        const float pitch = glm::radians(pitch_deg);
        return glm::normalize(glm::vec3{
            std::cos(yaw) * std::cos(pitch),
            std::sin(pitch),
            std::sin(yaw) * std::cos(pitch),
        });
    }

    [[nodiscard]] glm::vec3 right() const noexcept {
        return glm::normalize(glm::cross(forward(), glm::vec3{0.0f, 1.0f, 0.0f}));
    }

    void move(float forward_input, float right_input, float up_input, float dt, bool sprinting) noexcept {
        const float speed = move_speed * (sprinting ? sprint_multiplier : 1.0f);
        glm::vec3 delta = forward() * forward_input + right() * right_input;
        delta.y += up_input;
        if (glm::dot(delta, delta) > 0.0001f) {
            position += glm::normalize(delta) * speed * dt;
        }
    }

    [[nodiscard]] glm::mat4 view_matrix() const noexcept {
        return glm::lookAt(position, position + forward(), glm::vec3{0.0f, 1.0f, 0.0f});
    }

    [[nodiscard]] glm::mat4 projection_matrix(float aspect_ratio) const noexcept {
        const float safe_aspect = (aspect_ratio > 0.001f) ? aspect_ratio : 1.0f;
        return glm::perspective(glm::radians(fov_deg), safe_aspect, 0.25f, 1200.0f);
    }
};

}  // namespace irige::scene
