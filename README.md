# Irige Game Engine

**Irige** is a universal, data-oriented 3D game engine designed to scale cleanly from integrated GPUs to flagship discrete hardware—prioritizing low memory footprint, CPU cache locality, minimal draw-call overhead, and clean multi-language boundaries.

## Architecture (Rust + C11 ABI + C++20)

Irige combines three layers where each language plays to its strengths:

```
+-------------------------------------------------------------------+
|  Editor, Application & World Systems (C++20)                      |
|  src/main.cpp, src/editor/, src/scene/, src/world/, src/rhi/      |
+---------------------------------+---------------------------------+
                                  | Zero-overhead C11 ABI boundary
          +-----------------------+-----------------------+
          v                                               v
+-----------------------------------+   +---------------------------+
| Core C11 FFI Surface              |   | Native Script C11 ABI     |
| include/irige/c_api.h             |   | include/irige/script_api.h|
| Deterministic noise, telemetry    |   | Hot-reload Rust & C++20   |
+-----------------+-----------------+   +-------------+-------------+
                  | Static linking                    | Shadow-copied
                  v (irige_core)                      v .so / .dll / .dylib
+-----------------------------------+   +---------------------------+
| Memory-Safe Core Crate (Rust)     |   | Native Script Libraries   |
| crates/irige_core                 |   | examples/scripts/*        |
+-----------------------------------+   +---------------------------+
```

### Stage 1 Foundation
- **Rust Core Static Library (`crates/irige_core`)**: Memory-safe, race-free deterministic noise, integer hashing, heightfield evaluation, and engine/telemetry probes compiled via Cargo as a `staticlib`.
- **C11 ABI (`include/irige/c_api.h`)**: Zero-overhead, strictly C11-compatible ABI connecting Rust, C++20, and native extensions.
- **Zero-Allocation Frame Arena (`src/core/arena.hpp`)**: 16 MB pre-allocated linear bump allocator reset in $O(1)$ per frame with address alignment guards and peak usage tracking.
- **Fixed-Timestep Loop (`src/core/timer.hpp`)**: Decoupled 60 Hz simulation stepping with hitch clamping and Rust-backed EMA FPS/frame-time telemetry.
- **Scalable RHI (`src/rhi/`)**: Abstract `IRenderer` boundary with an **OpenGL 4.5 Core DSA** backend (`glNamedBufferStorage`, immutable vertex/index buffers, zero external GLAD generator needed).
- **Procedural Highland Terrain (`src/world/terrain.*`)**: Deterministic ridged FBM + terraced mesa plateaus powered by `irige_core` over the C11 ABI, central-difference normals, slope/altitude material blending, and quality tiers (`Low` to `Ultra`).
- **Cook-Torrance PBR Shaders (`shaders/pbr_terrain.*`)**: GGX normal distribution, Smith geometry, Schlick Fresnel, hemisphere sky/ground ambient lighting, exponential depth fog, and ACES filmic tone mapping.

### Stage 2 Editor UI & Hot-Reloadable Native Scripting
- **Dear ImGui (Docking Branch) Workspace (`src/editor/`)**: Sleek dark Godot-inspired slate/blue theme with a full-window dockspace, top simulation toolbar (`Play / Pause / Stop`, `Reload Scripts`, `Wireframe / Shaded` toggle, live telemetry pill), and 4 default docked panels:
  - **Scene Tree**: Hierarchical node list (`Root`, `MainCamera`, `SunLight`, `Terrain`, `EntitySwarm`) with `+ Add Node` and click-to-select.
  - **3D Viewport**: Live offscreen OpenGL 4.5 DSA Framebuffer Object (`src/rhi/framebuffer.*`) that resizes dynamically with panel dimensions; isolated mouse-look and WASD fly navigation activate only when hovered/focused.
  - **Inspector**: Context-sensitive controls for node `Transform`, `Camera` FOV/fly speed, `Sun` azimuth/elevation/intensity/color, `Fog` density, `Terrain` generator parameters with `Regenerate`, `EntitySwarm` ECS controls, and attached Native Script status.
  - **Asset Browser & Output Console**: Tabbed bottom dock with cached zero-allocation file navigation (double-click `.so`/`.dll`/`.dylib` to attach) and a scrollable ring-buffer log console (`INFO`, `WARN`, `ERROR`).
- **Native Rust & C++20 Hot-Reload Scripting (`include/irige/script_api.h`, `src/scripting/`)**:
  - Stable C11 `IrigeScriptVTable` (`on_ready`, `on_update(dt)`, `on_shutdown`) + `IrigeEngineAPI` callbacks for logging, node lookup/transforms, sun angle, and ECS swarm access (`get_entity_count`, `spawn_swarm`).
  - Cross-platform `NativeScriptHost` (`dlopen`/`dlsym` on Linux/macOS, `LoadLibraryW`/`GetProcAddress` on Windows) using shadow-copied temp binaries so scripts can be recompiled and reloaded live while the editor runs.
  - Working example scripts in both languages:
    - `examples/scripts/rust_day_cycle` (Rust `cdylib` smoothly animating the sun azimuth)
    - `examples/scripts/cpp_camera_bob` (C++20 shared library smoothly oscillating node/camera elevation)

### Stage 3 Rust SoA ECS & GPU Indirect Instancing
- **Fixed-Capacity Rust SoA Archetype ECS (`crates/irige_core`, `include/irige/c_api.h`)**:
  - `IrigeEcsWorld` pre-allocates Structure-of-Arrays component columns (`pos_x/y/z`, `vel_x/z`, `yaw`, `scale`, `color_r/g/b`, `roughness`, `mesh_id`, `flags`) up to `16,384` entities at initialization (`0` per-frame heap allocations).
  - `irige_ecs_step` steers entities within terrain bounds and grounds `pos_y` directly on the deterministic Rust terrain heightfield with zero per-entity FFI ping-pong.
  - `irige_ecs_cull_and_pack` evaluates 6-plane sphere frustum culling, groups visible entities contiguously by `mesh_id`, and writes tightly packed 80-byte `IrigeInstanceData` payloads directly into the frame's `LinearArena`.
- **OpenGL 4.5 DSA Megabuffer & `glMultiDrawElementsIndirect` (`src/rhi/mesh_library.*`, `src/rhi/instanced_pass.*`, `shaders/pbr_instanced.*`)**:
  - Static Megabuffer packs 3 procedural 3D meshes (`0 = Pawn/Capsule`, `1 = Obelisk/Pillar`, `2 = Crate/Monolith`) into one immutable VBO + EBO + VAO.
  - Fixed-capacity `GL_SHADER_STORAGE_BUFFER` (`binding = 0`) + `GL_DRAW_INDIRECT_BUFFER` render all visible entities across all 3 mesh types in **1 single `glMultiDrawElementsIndirect` draw call**, shaded with matching Cook-Torrance PBR, exponential atmospheric fog, and ACES filmic tone mapping.
- **Live Swarm Inspector & Telemetry Pill (`src/editor/`)**:
  - `EntitySwarm` node Inspector provides `Entity Count` slider (`0..16,384`), quick presets (`1K`, `5K`, `10K`), `Respawn`, `Frustum Culling` toggle, and `Simulation Speed` (`0.0x..3.0x`), with lossless `Play -> Stop` snapshot restoration.
  - Top toolbar telemetry pill displays live `FPS | ms | Draws | Visible / Total Entities | Arena B`.

### Stage 4 Directional PCF Shadows & glTF 2.0 PBR Importer
- **Directional Shadow Mapping (`src/rhi/shadow_pass.*`, `shaders/shadow_*.vert/.frag`)**:
  - OpenGL 4.5 DSA depth-only FBO (`1024`, `2048`, or `4096` resolution) with `GL_DEPTH_COMPONENT24`, hardware depth comparison (`GL_COMPARE_REF_TO_TEXTURE`, `GL_LEQUAL`), `GL_CLAMP_TO_BORDER` (`1.0`), and a texel-snapped orthographic light-space matrix aligned to `SunLight` to eliminate shadow edge shimmering.
  - Renders shadows from terrain, all 10,000+ instanced ECS entities (in 1 `glMultiDrawElementsIndirect` call), and imported glTF static meshes.
  - Upgraded `pbr_terrain.frag`, `pbr_instanced.frag`, and `pbr_mesh.frag` with 3x3 PCF soft filtering on `sampler2DShadow` and slope-scaled normal bias while keeping hemisphere ambient lighting and zero per-frame heap allocations.
- **glTF 2.0 / `.glb` Importer & PBR Texture Pipeline (`src/assets/gltf_importer.*`, `src/rhi/texture.*`, `src/rhi/mesh_pass.*`, `shaders/pbr_mesh.*`)**:
  - Fetches `jkuhlmann/cgltf` and `nothings/stb` (`stb_image.h`) into an isolated `SYSTEM`-include C11 target (`irige_asset_deps`) so engine code stays `-Werror` clean.
  - Parses `.glb` and `.gltf` scenes, bakes world node transforms, decodes embedded/external albedo (sRGB), tangent-space normal, and metallic-roughness RGBA8 mipmapped `Texture2D` assets via OpenGL 4.5 DSA, computes fallback area-weighted normals & Gram-Schmidt tangents, and uploads immutable GPU buffers.
  - Includes a built-in procedurally authored sample model (`assets/models/sample_pillar.glb`) instantiated on startup as `SamplePillar`, plus `+ Add Node -> MeshInstance (glTF)`, Asset Browser `.glb`/`.gltf` double-click/spawn, Material tint/scalar/shadow controls, and `SunLight` Shadow Settings.

### Stage 5 Interactive 3D Gizmos, Picking, `.irige` Scenes & Project Manager
- **Interactive 3D Transform Gizmos (`ImGuizmo`, `src/editor/`)**:
  - Fetches `CedricGuillemet/ImGuizmo` into an isolated static target (`imguizmo`) with `SYSTEM` headers and draws **Translate (`W`)**, **Rotate (`E`)**, and **Scale (`R`)** handles directly over the 3D Viewport FBO.
  - Top toolbar toggles (`Move [W]`, `Rotate [E]`, `Scale [R]`, `Local / World`, `Snap`) decompose world transforms back into local node transforms via parent inverse matrices (`YXZ` Euler order) and mark modified scenes dirty (`*` in window title) with **0 per-frame heap allocations**.
- **3D Viewport Click-to-Pick & Framing (`src/scene/picking.*`)**:
  - Screen-space ray unprojection (`screen_point_to_ray`) and fast Ray-vs-OBB picking using real glTF AABBs for `MeshInstance` nodes and proxy bounds for `SunLight`, `Camera3D`, `EntitySwarm`, and `Node3D`.
  - Left-clicking inside the 3D Viewport selects the nearest hit node without fighting `ImGuizmo` handles; pressing `F` smoothly frames the editor camera on the selected node.
- **Human-Readable `.irige` Scene Serialization (`src/scene/scene_serializer.*`)**:
  - Godot `.tscn`-inspired text format (`[irige_scene format=1]`, `[camera]`, `[sun]`, `[terrain]`, `[swarm]`, `[node name="..." type="..." parent="..."]`) with starter scene at `assets/scenes/default.irige`.
  - Menu bar (`File -> New Scene`, `Open Scene... [Ctrl+O]`, `Save Scene [Ctrl+S]`, `Save Scene As...`) and Asset Browser `[SCENE]` double-click re-sync GPU terrain, glTF models, and Rust ECS swarm on load.
- **Godot-Style Project Manager (`src/editor/project_manager.*`, `src/main.cpp`)**:
  - Startup & runtime switcher (`Project -> Project Manager...`) supporting 1-click **Starter Project**, **Create New Project** scaffolding (`project.irige`, `scenes/main.irige`, `assets/models/`, `scripts/`), **Open Existing Project**, recent-projects persistence, and CLI flags `--project <path>` / `--skip-project-manager`.

### Stage 6 Rust Spatial-Hash Physics, `CharacterBody3D` & Spring-Arm Camera
- **Zero-Allocation Rust 2D Spatial-Hash Physics Core (`crates/irige_core/src/physics.rs`, `include/irige/c_api.h`)**:
  - Fixed-capacity (`1024`) `IrigePhysicsWorld` stores oriented bounding boxes (`OBB`) synced lazily from active `MeshInstance` nodes inside a pre-allocated 64x64 2D spatial hash grid (`0` heap allocations on rebuild, query, or physics step).
  - Evaluates capsule-vs-terrain elevation and central-difference surface normals (`max_slope_deg` steep-cliff blocking + sliding) combined with iterative capsule-vs-OBB `move_and_slide`, gravity, and coyote-time jumping.
  - Provides `irige_physics_raycast_spring_arm` across both terrain heightfields and spatial-hash OBB colliders so third-person follow cameras smoothly snap in front of geometry without clipping underground or inside obstacles.
- **Godot-Style `CharacterBody3D` & Third-Person Play Controller (`src/scene/`, `src/editor/`)**:
  - First-class `NodeType::CharacterBody3D` node type serialized in `.irige` scenes (100% backwards-compatible with Stage 5 scenes), pickable in the 3D Viewport, editable via `ImGuizmo` in Edit Mode, and rendered via `MeshLibrary` submesh `0` in both directional shadow and PBR color passes using transient `LinearArena` staging.
  - Pressing **Play** engages camera-relative `WASD` movement (`Shift` sprint, `Space` jump, `RMB` third-person orbit, `Wheel` arm zoom), collision-aware spring-arm smoothing, and lossless **Play -> Stop** state restoration (`0` C++ / Rust / ImGui per-frame heap allocations).
  - Exposes `get_character_grounded` and `apply_character_impulse` on `IrigeEngineAPI` (`include/irige/script_api.h`) for Rust and C++20 native scripts.

### Stage 7 CPU/GPU Performance Upgrades, Modular OOP Refactor & Built-In Profiler
- **L2-Cached Heightmap & Rust Worker Thread Pool (`crates/irige_core`, `include/irige/c_api.h`)**:
  - Pre-bakes a `256x256` float heightmap cache (`IrigeHeightmap`, ~256 KB) rebuilt only when terrain `world_size`, `max_height`, `seed`, or `octaves` change, exposed via `irige_ecs_sync_heightmap` and `irige_physics_sync_heightmap`.
  - Replaces per-entity 9-octave noise evaluation in `irige_ecs_step` and terrain grounding / spring-arm raycasts in `physics.rs` with O(1) bilinear height and central-difference normal lookups.
  - Persistent zero-per-frame-allocation Rust `WorkerPool` (`std::thread` pool capped up to 8 workers) splits 10,000+ entity SoA arrays into cache-line-aligned 64-entity parallel chunks with bit-exact deterministic output.
- **Triple-Buffered Ring SSBO (`src/rhi/instanced_pass.hpp/.cpp`, `src/rhi/gl_loader.*`)**:
  - Allocates a 3-frame triple-buffered ring SSBO and matching indirect command buffer honoring `GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT`, advancing per-frame byte cursors across Shadow Swarm, Shadow Player, Color Swarm, and Color Player draws and binding exact ranges via `glBindBufferRange`.
- **Modular OOP Engine & Editor Architecture (`src/runtime/`, `src/rhi/`, `src/editor/panels/`)**:
  - **`EngineRuntime`**: UI-free and GL-free runtime owning `Scene`, `Camera`, `IrigeEcsWorld`, `IrigePhysicsWorld`, `AudioEngine`, `NativeScriptHost`, snapshots, and fixed-timestep simulation stepping.
  - **`RenderPipeline`**: Owns `GLRenderer`, `Framebuffer`, `ShadowPass`, `InstancedPass`, `MeshPass`, `MeshLibrary`, and glTF asset cache, executing Shadow and Offscreen PBR Color passes via `LinearArena` staging.
  - **Modular Panels (`IEditorPanel`)**: `SceneTreePanel`, `InspectorPanel`, `ViewportPanel`, and `AssetConsolePanel` driven by a lean `EditorApp` coordinator.
- **Built-In Per-Pass Frame Profiler (`src/core/profiler.hpp`, `AssetConsolePanel`)**:
  - Zero-allocation `FrameProfiler` tracking smoothed/raw/peak CPU milliseconds for `ECS Step`, `Physics`, `Audio`, `Cull & Pack`, `Shadow Pass`, `Color Pass`, `Editor UI`, and `Total Frame`, visualized live inside the **Profiler** tab (`0` C++ / Rust / ImGui heap allocations per steady-state frame).

### Stage 8 3D Spatial Audio Engine (`miniaudio`), `AudioSource3D` & Script Audio Triggers
- **Isolated `miniaudio` `0.11.26` Integration (`src/third_party/audio_deps.c`, `assets/audio/`)**:
  - Compiled inside a warning-isolated C11 static library (`irige_audio_deps`) decoding `.wav`, `.mp3`, `.flac`, and `.ogg` (`stb_vorbis`) assets with bundled procedural `.wav` clips (`ambient_pad.wav`, `beacon_chime.wav`).
- **OOP Zero-Allocation 3D `AudioEngine` (`src/audio/audio_engine.hpp/.cpp`)**:
  - Fixed-capacity (`kMaxAudioSources = 64`) sound slots synchronized with `EngineRuntime` `Play / Pause / Stop` lifecycle, automatic **Null backend (`ma_backend_null`)** fallback when audio hardware is unavailable, and live 3D camera listener tracking (`0` per-frame heap allocations).
- **Godot-Style `AudioSource3D` & Editor Workflow (`src/scene/`, `src/editor/panels/`)**:
  - Serialized `NodeType::AudioSource3D` (`audio_path`, `volume`, `pitch`, `min_distance`, `max_distance`, `spatialized`, `looping`, `autoplay`), viewport picking/gizmo support, starter `BeaconAudio` node near `SamplePillar`, Inspector preview controls, `[AUDIO]` badges in the Asset Browser, and live `ProfilePass::Audio` profiler telemetry.
- **Native Script Audio Triggers (`include/irige/script_api.h`, `src/runtime/engine_runtime.cpp`)**:
  - Exposes `play_audio_node`, `stop_audio_node`, and `set_audio_volume` on `IrigeEngineAPI` for Rust and C++20 native scripts.

### Stage 9 glTF 2.0 Skeletal Animation, Crossfade Blending & GPU Skinning
- **glTF 2.0 Skeleton & Keyframe Importer (`src/assets/skeleton.hpp`, `src/assets/gltf_importer.*`)**:
  - Extracts `JOINTS_0`, normalized `WEIGHTS_0`, `cgltf_skin` inverse bind matrices, topological parent-before-child joint hierarchies (`kMaxBones = 128`), and `LINEAR`/`STEP` `cgltf_animation` tracks, plus a procedurally authored rigged starter character at `assets/models/sample_character.glb` (`8` bones, `Idle` and `Run` clips).
- **Zero-Allocation `AnimationPlayer` (`src/animation/animation_player.*`, `src/core/profiler.hpp`)**:
  - Pre-allocated fixed-capacity `128`-bone TRS and matrix buffers supporting linear position/scale interpolation, shortest-path quaternion SLERP, looping, playback speed, timeline scrubbing, smooth crossfade blending (`crossfade_to`), and `ProfilePass::Animation` telemetry (`0` per-frame heap allocations).
- **Triple-Buffered GPU Skinning & Animated Shadows (`src/rhi/bone_palette_buffer.hpp`, `shaders/pbr_skinned.vert`, `shaders/shadow_skinned.vert`)**:
  - Rings `GL_SHADER_STORAGE_BUFFER` (`binding = 1`) bone palettes across `MeshPass` and `ShadowPass` inside `RenderPipeline`, applying 4-bone linear blend skinning for Cook-Torrance PBR shading and live animated 3x3 PCF directional shadows without GPU pipeline stalls.
- **Character Auto-Blending, Inspector Controls & Script API (`src/runtime/`, `src/editor/panels/`, `include/irige/script_api.h`)**:
  - Upgraded `CharacterBody3D` to render `sample_character.glb` with automatic `Idle` <-> `Run` crossfade blending based on horizontal speed (with graceful capsule fallback when no model is assigned), `AnimationPlayer (Skeletal)` Inspector controls, `.irige` serialization, `ProjectManager` template copying, and `play_animation(ctx, node_id, clip_index, crossfade_sec)` on `IrigeEngineAPI`.

### Stage 10 Editor-Free Standalone Runtime, Game Packager & Zero-Alloc Undo/Redo
- **Editor-Free Standalone Player (`irige_runtime`, `src/runtime/runtime_main.cpp`)**:
  - Split engine core, RHI, assets, animation, 3D audio, physics/ECS bindings, and scripting into a static `irige_runtime_lib` target completely free of ImGui, ImGuizmo, and editor UI code, linked by both `irige_engine` and `irige_runtime`.
  - Added direct-to-backbuffer `RenderPipeline::render_backbuffer` skipping offscreen editor FBO creation (`use_offscreen_fbo = false`), launching directly into Play Mode from `./project.irige` (or `--project <dir>`) with `WASD`, `Shift` sprint, `Space` jump, locked mouse-look orbit, scroll zoom, `Tab` cursor unlock, `Esc` quit, `--width`, `--height`, `--fullscreen`, `--max-frames`, and `--null-audio` (`0` steady-state `operator new`).
- **One-Click Game Exporter (`src/editor/game_exporter.*`, `Project -> Export Game...`)**:
  - Packages `irige_runtime`, `project.irige`, `shaders/`, `assets/`, `.irige` scenes, and project-referenced native Rust/C++20 shared libraries (`*.so` / `*.dll`) into a self-contained runnable game directory, preserving executable permissions and reporting exported file counts and total size.
- **Zero-Allocation Undo/Redo Stack (`src/editor/undo_stack.*`, `Ctrl+Z` / `Ctrl+Y` / `Ctrl+Shift+Z`)**:
  - Fixed-capacity `64`-entry circular `UndoStack` backed by pre-allocated `SceneSnapshot` entries (`0` heap allocations on push/undo/redo), coalescing continuous `ImGuizmo` and Inspector slider/drag/text edits cleanly, restoring transforms, node additions/removals, materials, terrain, swarm, audio, animation, and scripts, and clearing cleanly across scene/project switches.

### Stage 11 Async Background Asset Streaming & GPU Texture Compression
- **Two-Phase glTF Importer & Persistent OOP `AssetStreamer` (`src/assets/gltf_importer.*`, `src/assets/asset_streamer.*`)**:
  - Split glTF/GLB loading into pure CPU decoding (`GltfImporter::load_cpu_model` on any non-GL thread with optional box-filter max-dimension downscaling) and main-thread OpenGL 4.5 DSA uploading (`GltfImporter::upload_cpu_model`).
  - `AssetStreamer` owns a persistent worker `std::thread` and fixed-capacity `64`-entry circular queues (`request_model` deduplication, throttled `pump_gpu_uploads(max_uploads_per_frame)` with `0` heap allocations when idle, deterministic `flush_pending()`, and clean destructor shutdown).
- **GPU Texture Compression & Mipmap VRAM Budget (`src/rhi/gl_loader.*`, `src/rhi/texture.*`)**:
  - Extended `gl_loader` with core extension probing (`glGetStringi`, `GL_NUM_EXTENSIONS`, `glGetTextureLevelParameteriv`) and compressed texture formats, probing `TextureCompressionCaps` once at RHI init (`BC7 / BPTC` -> `DXT5 / S3TC` -> `GL_SRGB8_ALPHA8` / `GL_RGBA8`).
  - Added `TextureBudgetConfig` (`enable_compression`, `TextureQuality` = `Low / Medium / High / Ultra`, `vram_budget_mb`), driver-backed `Texture2D::vram_bytes()` reporting, and zero-allocation live `apply_mip_bias` (`GL_TEXTURE_BASE_LEVEL` / `GL_TEXTURE_MAX_LEVEL`) updates without reloading from disk.
- **Pipeline, Runtime & Profiler Integration (`src/rhi/render_pipeline.*`, `src/runtime/runtime_main.cpp`, `src/editor/panels/`)**:
  - Background asset streaming inside the editor shows `[Streaming]` status until ready, then seamlessly swaps in PBR/skinned meshes and syncs `EngineRuntime` physics colliders and skeletons.
  - Wired `irige_runtime --quality low|medium|high|ultra` to configure `TextureBudgetConfig` and directional shadow resolution automatically.
  - Added a zero-allocation **VRAM & Streaming** section in `AssetConsolePanel` (**Profiler** tab) with a live `VRAM Used / Budget (MB)` constant-vertex bar, active compression format + `GPU Compression` toggle, `Texture Quality (Mip Bias)` selector, and live `Pending / Uploaded / Cached Models` counters.

## Prerequisites

- **CMake** 3.20+
- **Git**
- **Rust toolchain** (`cargo` & `rustc` via [rustup](https://rustup.rs))
- **C++20 / C11 compiler**: GCC 12+, Clang 15+, MSVC 2022+, or MinGW-w64

CMake automatically locates `cargo`, builds `crates/irige_core` and `examples/scripts/rust_day_cycle`, compiles `examples/scripts/cpp_camera_bob`, and fetches GLFW 3.4, GLM 1.0.1, Dear ImGui (`docking`), `ImGuizmo`, `cgltf`, `stb`, and `miniaudio` `0.11.26`.

> **Linux note:** Ensure X11/Wayland and OpenGL development headers are installed:
> ```bash
> sudo apt install libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libgl1-mesa-dev
> ```

## Build & Run

### Release Build (Recommended)
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

### Debug Build
```bash
cmake -B build-debug -DCMAKE_BUILD_TYPE=Debug
cmake --build build-debug --config Debug
```

### Run Unit & Integration Tests
```bash
cargo test --manifest-path crates/irige_core/Cargo.toml
ctest --test-dir build --output-on-failure
```

### Launch Editor
- **Linux:** `./build/irige_engine`
- **Windows (MSVC):** `.\build\Release\irige_engine.exe`
- **Windows (MinGW):** `.\build\irige_engine.exe`

Optional flags:
```bash
./build/irige_engine --quality high --skip-project-manager
./build/irige_engine --project /path/to/my_game
```

### Launch Standalone Runtime (`irige_runtime`)
```bash
./build/irige_runtime --project . --width 1280 --height 720
./build/irige_runtime --fullscreen --quality high
./build/irige_runtime --project /path/to/exported_game --max-frames 300 --null-audio
```

### Live Hot-Reload Workflow
1. Launch the editor and open **Starter Project**, then click **Play** in the top toolbar (`SunLight` runs `rust_day_cycle` and `MainCamera` runs `cpp_camera_bob`).
2. Edit either `examples/scripts/rust_day_cycle/src/lib.rs` or `examples/scripts/cpp_camera_bob/camera_bob.cpp`.
3. Rebuild the scripts while the editor remains open:
   ```bash
   cmake --build build --target rust_day_cycle_script cpp_camera_bob
   ```
4. Click **Reload Scripts** in the toolbar to immediately hot-swap the updated native library.

## Editor Controls
- `Right-Click + Drag` (inside **3D Viewport**) — Free-fly look (`Stopped`) or third-person spring-arm orbit (`Playing`)
- `W A S D` + `E / Q` (`Stopped` + RMB) — Fly navigation (`Shift` to sprint)
- `W A S D` + `Space` + `Shift` (`Playing` with active `CharacterBody3D`) — Third-person move, jump, and sprint relative to camera yaw
- `Left-Click` (inside **3D Viewport**, `Stopped`) — Pick 3D node / interact with `ImGuizmo` handles
- `W` / `E` / `R` (`Stopped`, when RMB is not held) — Switch Gizmo mode (`Move` / `Rotate` / `Scale`)
- `F` (`Stopped`, when Viewport focused) — Smoothly frame camera on selected node
- `Scroll` (over **3D Viewport**) — Adjust camera FOV (`Stopped`) or spring-arm length (`Playing`)
- `Left / Right Arrow` (`Stopped`, while Viewport fly active) — Rotate sun azimuth
- `Ctrl + S` / `Ctrl + O` — Save / Open `.irige` scene
- `Ctrl + Z` / `Ctrl + Y` (`Ctrl + Shift + Z`) — Undo / Redo (`Stopped` mode)
- `F1` — Toggle wireframe / shaded rendering
- `Ctrl + Q` — Quit editor

## Roadmap
- **Stage 12:** Cascaded shadow maps (CSM), frustum-clustered point/spot lighting, and skeletal animation layers/IK.
- **Stage 13:** Vulkan RHI backend drop-in and multi-threaded render command recording.

## License
MIT — see [LICENSE](LICENSE).
