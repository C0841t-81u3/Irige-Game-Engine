#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

#include "scene/camera.hpp"
#include "scene/project_manifest.hpp"
#include "scene/scene.hpp"

namespace irige::editor {

struct ExportRequest {
    scene::ProjectManifest project{};
    std::filesystem::path output_dir{};
    std::filesystem::path exe_dir{};
    std::filesystem::path engine_root{};
    const scene::Scene* active_scene{nullptr};
    const scene::Camera* active_camera{nullptr};
};

struct ExportResult {
    bool success{false};
    std::size_t files_copied{0};
    std::uint64_t total_bytes{0};
    std::filesystem::path runtime_binary{};
    std::string error_message{};
};

/// Packages the active project into a self-contained runnable game directory containing
/// `irige_runtime`, `project.irige`, `shaders/`, `assets/`, scenes, and referenced native scripts.
class GameExporter {
public:
    [[nodiscard]] static ExportResult export_project(const ExportRequest& request);
    [[nodiscard]] static std::filesystem::path find_runtime_binary(
        const std::filesystem::path& exe_dir,
        const std::filesystem::path& engine_root);
};

}  // namespace irige::editor
