#pragma once

#include "editor/panels/inspector_panel.hpp"

struct ImVec4;

namespace irige::assets {
struct GpuMeshModel;
}

namespace irige::editor::detail {

const assets::GpuMeshModel* draw_model_assignment_controls(
    EditorContext& ctx,
    scene::SceneNode& node,
    const char* hint,
    const char* empty_msg,
    const ImVec4& empty_col);

void draw_model_metrics(const assets::GpuMeshModel* model);

}  // namespace irige::editor::detail
