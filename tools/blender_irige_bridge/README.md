# Irige Live-Sync Bridge (Blender 3.6+ / 4.x Add-on)

The **Irige Live-Sync Bridge** is a standalone, MIT-licensed Blender add-on that exports `.glb` meshes and atomic sync manifests to `<project>/.irige_bridge/sync_manifest.txt`, allowing a running **Irige Game Engine** editor instance to hot-reload models and scene transforms within ~250 ms with zero GPL contamination in the engine codebase.

## Installation in Blender

1. Open **Blender 3.6+ or 4.x**.
2. Go to **Edit → Preferences → Add-ons → Install...** (or **Install from Disk...** in Blender 4.2+).
3. Select `tools/blender_irige_bridge/irige_bridge_addon.py`.
4. Enable **Import-Export: Irige Live-Sync Bridge**.

## Usage

1. In Blender's **3D Viewport**, press `N` to open the sidebar and select the **Irige** tab.
2. Set **Project** (`Irige Project Directory`) to your active Irige project root (the directory containing `project.irige` and `assets/`).
3. In Irige Editor, ensure **Bridge: Watching** is enabled in the top toolbar (enabled by default).
4. Click:
   - **Sync Selected to Irige** (`irige.sync_selected`): Exports the selected mesh object(s) to `<project>/assets/models/<name>.glb` (Blender Z-up → Irige Y-up, local geometry centered at origin with world transform stored separately so there is no double-transform) and atomically writes `<project>/.irige_bridge/sync_manifest.txt`.
   - **Export Full Scene** (`irige.export_full_scene`): Exports all visible scene meshes to `<project>/assets/models/*.glb` and writes a multi-node `action=sync_scene` manifest.

## Sync Manifest Format

The bridge communicates via human-readable key-value packets atomically replaced at `<project>/.irige_bridge/sync_manifest.txt`:

```ini
seq=42
action=sync_model
node_name=HeroMesh
asset_path=assets/models/HeroMesh.glb
position=1.000000,2.000000,-3.000000
rotation_deg=0.000000,90.000000,0.000000
scale=1.000000,1.000000,1.000000
```

Multi-mesh syncs use `action=sync_scene` with `[node]` blocks per mesh. Irige's `BlenderBridgeService` validates the monotonic `seq` counter, forces GPU model cache invalidation, streams updated `.glb` assets off-thread via `AssetStreamer`, updates or spawns matching `MeshInstance` nodes, records an `UndoStack` entry, and logs `[Bridge] Synced <node_name> from Blender` to the Output Console.
