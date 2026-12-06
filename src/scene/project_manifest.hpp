#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace irige::scene {

struct ProjectManifest {
    static constexpr int kFormatVersion = 1;

    std::string name{"Irige Starter Project"};
    std::string version{"0.1.0"};
    std::string main_scene{"assets/scenes/default.irige"};
    std::string assets_dir{"assets"};
    std::filesystem::path root_dir{};
};

[[nodiscard]] ProjectManifest starter_project_manifest(const std::filesystem::path& engine_root);

bool save_project_manifest(
    const std::filesystem::path& project_dir,
    const ProjectManifest& manifest,
    std::string& out_error);

bool load_project_manifest(
    const std::filesystem::path& path_or_dir,
    ProjectManifest& out_manifest,
    std::string& out_error);

}  // namespace irige::scene
