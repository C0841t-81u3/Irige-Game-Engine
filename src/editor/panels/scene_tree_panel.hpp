#pragma once

#include "editor/panels/editor_panel.hpp"

namespace irige::editor {

/// Hierarchical scene graph outliner panel (`Scene Tree`) supporting node selection,
/// creation (`+ Add Node`), and safe deletion of non-core nodes.
class SceneTreePanel final : public IEditorPanel {
public:
    void draw(EditorContext& ctx) override;

private:
    void draw_node_recursive(EditorContext& ctx, const scene::SceneNode& node);
};

}  // namespace irige::editor
