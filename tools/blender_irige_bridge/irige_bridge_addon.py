# MIT License
#
# Copyright (c) 2026 Irige Game Engine Contributors
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.

bl_info = {
    "name": "Irige Live-Sync Bridge",
    "author": "Irige Game Engine Contributors",
    "version": (1, 0, 0),
    "blender": (3, 6, 0),
    "location": "View3D > Sidebar (N) > Irige",
    "description": "Exports .glb assets and atomic sync manifests for live hot-reload in Irige Game Engine",
    "category": "Import-Export",
}

import math
import os
import re
import bpy
from mathutils import Matrix, Vector


def sanitize_filename(name: str) -> str:
    cleaned = re.sub(r"[^A-Za-z0-9_-]+", "_", name).strip("_")
    return cleaned if cleaned else "mesh"


def sanitize_node_name(name: str) -> str:
    cleaned = re.sub(r"[\r\n=\x00-\x1f]+", "_", name).strip()
    if not cleaned:
        cleaned = "MeshInstance"
    return cleaned[:63]


def blender_matrix_to_irige_transform(matrix_world: Matrix):
    """Converts a Blender Z-up 4x4 matrix to Irige Y-up position, YXZ Euler deg, and scale."""
    c4 = Matrix((
        (1.0, 0.0, 0.0, 0.0),
        (0.0, 0.0, 1.0, 0.0),
        (0.0, -1.0, 0.0, 0.0),
        (0.0, 0.0, 0.0, 1.0),
    ))
    m_irige = c4 @ matrix_world @ c4.transposed()

    pos = (m_irige[0][3], m_irige[1][3], m_irige[2][3])

    c0 = Vector((m_irige[0][0], m_irige[1][0], m_irige[2][0]))
    c1 = Vector((m_irige[0][1], m_irige[1][1], m_irige[2][1]))
    c2 = Vector((m_irige[0][2], m_irige[1][2], m_irige[2][2]))

    sx = max(c0.length, 1e-5)
    sy = max(c1.length, 1e-5)
    sz = max(c2.length, 1e-5)

    if c0.cross(c1).dot(c2) < 0.0:
        sx = -sx
        c0 = -c0

    r0 = c0 / abs(sx)
    r1 = c1 / sy
    r2 = c2 / sz

    # Decompose intrinsic Ry(y) * Rx(x) * Rz(z) matching irige::scene::Transform::from_matrix
    rx = math.asin(max(-1.0, min(1.0, -r2.y)))
    cos_x = math.cos(rx)
    if abs(cos_x) > 1e-4:
        ry = math.atan2(r2.x, r2.z)
        rz = math.atan2(r0.y, r1.y)
    else:
        rz = 0.0
        ry = math.atan2(-r0.z, r0.x)

    rot_deg = (math.degrees(rx), math.degrees(ry), math.degrees(rz))
    scale = (max(abs(sx), 0.01), max(abs(sy), 0.01), max(abs(sz), 0.01))
    return pos, rot_deg, scale


def read_existing_seq(manifest_path: str) -> int:
    if not os.path.isfile(manifest_path):
        return 0
    try:
        with open(manifest_path, "r", encoding="utf-8") as f:
            for line in f:
                stripped = line.strip()
                if stripped.startswith("seq="):
                    val = int(stripped.split("=", 1)[1].strip())
                    return max(0, val)
    except (OSError, ValueError):
        return 0
    return 0


def build_gltf_export_kwargs(filepath: str) -> dict:
    desired = {
        "filepath": filepath,
        "export_format": "GLB",
        "use_selection": True,
        "export_yup": True,
        "export_apply": True,
        "export_texcoords": True,
        "export_normals": True,
        "export_tangents": False,
        "export_materials": "EXPORT",
        "export_animations": True,
        "export_skins": True,
        "export_draco_mesh_compression_enable": False,
    }
    supported = {p.identifier for p in bpy.ops.export_scene.gltf.get_rna_type().properties}
    return {k: v for k, v in desired.items() if k in supported}


def export_object_glb(context, obj, bridge_dir: str, models_dir: str, used_filenames: set) -> str:
    base_name = sanitize_filename(obj.name)
    candidate = base_name
    suffix = 1
    while candidate in used_filenames:
        candidate = f"{base_name}_{suffix}"
        suffix += 1
    used_filenames.add(candidate)

    filename = f"{candidate}.glb"
    tmp_glb = os.path.join(bridge_dir, f"_tmp_{filename}")
    final_glb = os.path.join(models_dir, filename)

    view_layer = context.view_layer
    prev_active = view_layer.objects.active
    prev_selected = [o for o in context.selected_objects]
    prev_mode = prev_active.mode if prev_active else "OBJECT"

    if prev_active and prev_mode != "OBJECT":
        bpy.ops.object.mode_set(mode="OBJECT")

    armature = obj.find_armature() if obj.type == "MESH" else None
    temp_obj = None
    saved_arm_matrix = None

    try:
        for o in context.selected_objects:
            o.select_set(False)

        if armature is not None:
            saved_arm_matrix = armature.matrix_world.copy()
            armature.matrix_world = Matrix.Identity(4)
            armature.select_set(True)
            obj.select_set(True)
            view_layer.objects.active = obj
        else:
            temp_obj = obj.copy()
            temp_obj.animation_data_clear()
            temp_obj.parent = None
            temp_obj.matrix_world = Matrix.Identity(4)
            context.scene.collection.objects.link(temp_obj)
            temp_obj.select_set(True)
            view_layer.objects.active = temp_obj

        kwargs = build_gltf_export_kwargs(tmp_glb)
        bpy.ops.export_scene.gltf(**kwargs)
        os.replace(tmp_glb, final_glb)
    finally:
        if temp_obj is not None:
            bpy.data.objects.remove(temp_obj, do_unlink=True)
        if armature is not None and saved_arm_matrix is not None:
            armature.matrix_world = saved_arm_matrix
        if os.path.exists(tmp_glb):
            try:
                os.remove(tmp_glb)
            except OSError:
                pass
        for o in context.selected_objects:
            o.select_set(False)
        for o in prev_selected:
            if o.name in bpy.data.objects:
                o.select_set(True)
        if prev_active and prev_active.name in bpy.data.objects:
            view_layer.objects.active = prev_active
            if prev_mode != "OBJECT":
                try:
                    bpy.ops.object.mode_set(mode=prev_mode)
                except RuntimeError:
                    pass

    return f"assets/models/{filename}"


def write_manifest_atomic(bridge_dir: str, seq: int, action: str, entries: list) -> str:
    manifest_path = os.path.join(bridge_dir, "sync_manifest.txt")
    tmp_path = os.path.join(bridge_dir, "sync_manifest.txt.tmp")

    lines = [
        f"seq={seq}",
        f"action={action}",
    ]
    for node_name, asset_path, pos, rot_deg, scale in entries:
        if action == "sync_scene":
            lines.append("[node]")
        lines.extend([
            f"node_name={node_name}",
            f"asset_path={asset_path}",
            f"position={pos[0]:.6f},{pos[1]:.6f},{pos[2]:.6f}",
            f"rotation_deg={rot_deg[0]:.6f},{rot_deg[1]:.6f},{rot_deg[2]:.6f}",
            f"scale={scale[0]:.6f},{scale[1]:.6f},{scale[2]:.6f}",
        ])

    payload = "\n".join(lines) + "\n"
    with open(tmp_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(payload)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp_path, manifest_path)
    return manifest_path


def run_sync_objects(operator, context, target_objects: list, action: str):
    props = context.scene.irige_bridge
    raw_dir = bpy.path.abspath(props.project_dir).strip()
    if not raw_dir or not os.path.isdir(raw_dir):
        operator.report({"ERROR"}, "Set a valid Irige Project Directory first.")
        return {"CANCELLED"}

    mesh_objs = [o for o in target_objects if o.type == "MESH"]
    if not mesh_objs:
        operator.report({"WARNING"}, "No mesh objects found to sync to Irige.")
        return {"CANCELLED"}

    bridge_dir = os.path.join(raw_dir, ".irige_bridge")
    models_dir = os.path.join(raw_dir, "assets", "models")
    os.makedirs(bridge_dir, exist_ok=True)
    os.makedirs(models_dir, exist_ok=True)

    manifest_path = os.path.join(bridge_dir, "sync_manifest.txt")
    next_seq = max(props.last_seq, read_existing_seq(manifest_path)) + 1

    used_filenames = set()
    entries = []
    for obj in mesh_objs:
        asset_rel = export_object_glb(context, obj, bridge_dir, models_dir, used_filenames)
        xform_source = obj.find_armature() or obj
        pos, rot_deg, scale = blender_matrix_to_irige_transform(xform_source.matrix_world)
        entries.append((sanitize_node_name(obj.name), asset_rel, pos, rot_deg, scale))

    effective_action = "sync_model" if (action == "sync_model" and len(entries) == 1) else "sync_scene"
    write_manifest_atomic(bridge_dir, next_seq, effective_action, entries)

    props.last_seq = next_seq
    props.last_status = f"Synced {len(entries)} mesh(es) (seq={next_seq})"
    operator.report({"INFO"}, f"[Irige Bridge] {props.last_status}")
    return {"FINISHED"}


class IrigeBridgeProperties(bpy.types.PropertyGroup):
    project_dir: bpy.props.StringProperty(
        name="Irige Project Directory",
        description="Root directory of the target Irige Game Engine project",
        subtype="DIR_PATH",
        default="",
    )
    last_seq: bpy.props.IntProperty(
        name="Last Sequence",
        default=0,
        min=0,
    )
    last_status: bpy.props.StringProperty(
        name="Status",
        default="Ready",
    )


class IRIGE_OT_sync_selected(bpy.types.Operator):
    bl_idname = "irige.sync_selected"
    bl_label = "Sync Selected to Irige"
    bl_description = "Export selected mesh object(s) as .glb (Y-up) and trigger live hot-reload in Irige"
    bl_options = {"REGISTER"}

    def execute(self, context):
        selected = list(context.selected_objects)
        return run_sync_objects(self, context, selected, "sync_model")


class IRIGE_OT_export_full_scene(bpy.types.Operator):
    bl_idname = "irige.export_full_scene"
    bl_label = "Export Full Scene"
    bl_description = "Export all visible scene meshes as .glb (Y-up) and sync the full scene to Irige"
    bl_options = {"REGISTER"}

    def execute(self, context):
        scene_objs = [o for o in context.scene.objects if o.visible_get()]
        return run_sync_objects(self, context, scene_objs, "sync_scene")


class IRIGE_PT_bridge_panel(bpy.types.Panel):
    bl_label = "Irige Live-Sync Bridge"
    bl_idname = "IRIGE_PT_bridge_panel"
    bl_space_type = "VIEW_3D"
    bl_region_type = "UI"
    bl_category = "Irige"

    def draw(self, context):
        layout = self.layout
        props = context.scene.irige_bridge

        col = layout.column(align=True)
        col.prop(props, "project_dir", text="Project")

        layout.separator()
        col_ops = layout.column(align=True)
        col_ops.scale_y = 1.25
        col_ops.operator("irige.sync_selected", icon="EXPORT")
        col_ops.operator("irige.export_full_scene", icon="SCENE_DATA")

        layout.separator()
        box = layout.box()
        box.label(text=f"Status: {props.last_status}", icon="INFO")
        if props.last_seq > 0:
            box.label(text=f"Last seq: {props.last_seq}")


CLASSES = (
    IrigeBridgeProperties,
    IRIGE_OT_sync_selected,
    IRIGE_OT_export_full_scene,
    IRIGE_PT_bridge_panel,
)


def register():
    for cls in CLASSES:
        bpy.utils.register_class(cls)
    bpy.types.Scene.irige_bridge = bpy.props.PointerProperty(type=IrigeBridgeProperties)


def unregister():
    if hasattr(bpy.types.Scene, "irige_bridge"):
        del bpy.types.Scene.irige_bridge
    for cls in reversed(CLASSES):
        bpy.utils.unregister_class(cls)


if __name__ == "__main__":
    register()
