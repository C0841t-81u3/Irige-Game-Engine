#pragma once

#include "editor/panels/editor_panel.hpp"

namespace irige::assets {
struct Skeleton;
}

namespace irige::editor {

/// Context-sensitive property inspector for the currently selected `SceneNode`
/// (`Transform`, `Camera`, `SunLight`/Shadows, `Terrain`, `EntitySwarm`, `MeshInstance`,
/// `CharacterBody3D`, `AnimationPlayer`, `AudioSource3D`, and attached `NativeScriptHost` slot).
class InspectorPanel final : public IEditorPanel {
public:
    void draw(EditorContext& ctx) override;

private:
    void draw_transform_section(EditorContext& ctx, scene::SceneNode& node);
    void draw_camera_section(EditorContext& ctx);
    void draw_sun_section(EditorContext& ctx, scene::SceneNode& node);
    void draw_terrain_section(EditorContext& ctx);
    void draw_swarm_section(EditorContext& ctx);
    void draw_mesh_section(EditorContext& ctx, scene::SceneNode& node);
    void draw_character_section(EditorContext& ctx, scene::SceneNode& node);
    void draw_animation_section(
        EditorContext& ctx,
        scene::SceneNode& node,
        const assets::Skeleton& skeleton);
    void draw_audio_section(EditorContext& ctx, scene::SceneNode& node);
    void draw_script_section(EditorContext& ctx, scene::SceneNode& node, bool is_playing, bool is_paused);
};

}  // namespace irige::editor
