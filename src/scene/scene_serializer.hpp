#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include "scene/camera.hpp"
#include "scene/scene.hpp"

namespace irige::scene {

/// Human-readable, Godot `.tscn`-inspired text serializer for `.irige` scene files.
/// Zero external dependencies; transactional loads keep caller state untouched on failure.
class SceneSerializer {
public:
    static constexpr int kFormatVersion = 1;

    static bool save(
        const std::filesystem::path& path,
        const Scene& scene,
        const Camera& camera,
        std::string& out_error);

    static bool load(
        const std::filesystem::path& path,
        Scene& out_scene,
        Camera& out_camera,
        std::string& out_error);

    static std::string serialize_to_string(
        const Scene& scene,
        const Camera& camera);

    static bool deserialize_from_string(
        std::string_view text,
        Scene& out_scene,
        Camera& out_camera,
        std::string& out_error);
};

}  // namespace irige::scene
