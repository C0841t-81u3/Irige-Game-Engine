# Irige Game Engine

**Irige** is a universal, data-oriented 3D game engine designed to scale cleanly from integrated GPUs to flagship discrete hardware—prioritizing low memory footprint, CPU cache locality, minimal draw-call overhead, and clean multi-language boundaries.

## Architecture (Rust + C11 ABI + C++20)

Irige combines three layers where each language plays to its strengths:

```
+-------------------------------------------------------------------+
|  Application & World Systems (C++20)                              |
|  src/main.cpp, src/core/, src/scene/, src/world/, src/rhi/        |
+---------------------------------+---------------------------------+
                                  | Zero-overhead C ABI boundary
                                  v
+-------------------------------------------------------------------+
|  Stable C11 FFI Surface (include/irige/c_api.h)                   |
|  POD structs, deterministic hashes/noise, telemetry, plugins      |
+---------------------------------+---------------------------------+
                                  | Static linking (irige_core)
                                  v
+-------------------------------------------------------------------+
|  Memory-Safe Core Crate (Rust — crates/irige_core)                |
|  crate-type = ["staticlib"], panic-free deterministic math & core |
+-------------------------------------------------------------------+
```

### Stage 1 Foundation
- **Rust Core Static Library (`crates/irige_core`)**: Memory-safe, race-free deterministic noise, integer hashing, heightfield evaluation, and engine/telemetry probes compiled via Cargo as a `staticlib`.
- **C11 ABI (`include/irige/c_api.h`)**: Zero-overhead, strictly C11-compatible ABI connecting Rust, C++20, and future native plugins or scripting runtimes.
- **Zero-Allocation Frame Arena (`src/core/arena.hpp`)**: 16 MB pre-allocated linear bump allocator reset in $O(1)$ per frame with alignment guards and peak usage tracking.
- **Fixed-Timestep Loop (`src/core/timer.hpp`)**: Decoupled 60 Hz simulation stepping with hitch clamping and Rust-backed EMA FPS/frame-time telemetry.
- **Scalable RHI (`src/rhi/`)**: Abstract `IRenderer` hardware boundary architected for a drop-in **Vulkan** backend alongside the Stage 1 **OpenGL 4.5 Core DSA** backend (`glNamedBufferStorage`, immutable vertex/index buffers, zero external GLAD generator needed).
- **Procedural Alpine Highland Terrain (`src/world/terrain.*`)**: Deterministic ridged FBM + terraced mesa plateaus powered by `irige_core` over the C11 ABI, central-difference normals, slope/altitude material blending, and quality tiers (`Low` to `Ultra`) scaling from integrated to flagship GPUs.
- **Cook-Torrance PBR Shaders (`shaders/pbr_terrain.*`)**: GGX normal distribution, Smith geometry, Schlick Fresnel, hemisphere sky/ground ambient lighting, exponential depth fog, and ACES filmic tone mapping.
- **3D Perspective Camera (`src/scene/camera.hpp`)**: Smooth WASD + mouse look + terrain collision clamping.

## Prerequisites

- **CMake** 3.20+
- **Git**
- **Rust toolchain** (`cargo` & `rustc` via [rustup](https://rustup.rs))
- **C++20 / C11 compiler**: GCC 12+, Clang 15+, MSVC 2022+, or MinGW-w64

CMake automatically locates `cargo`, builds `crates/irige_core`, and fetches GLFW 3.4 and GLM 1.0.1.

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

### Run Rust Core Unit Tests
```bash
cargo test --manifest-path crates/irige_core/Cargo.toml
```

### Launch Engine
- **Linux:** `./build/irige_engine`
- **Windows (MSVC):** `.\build\Release\irige_engine.exe`
- **Windows (MinGW):** `.\build\irige_engine.exe`

Optional quality preset flag (`low`, `medium`, `high`, `ultra`; defaults to `medium`):
```bash
./build/irige_engine --quality high
```

## Controls
- `W A S D` — Move horizontally (`Shift` to sprint)
- `E / Q` — Move up / down
- `Mouse` — Look around (`Scroll` adjusts FOV)
- `Left / Right Arrow` — Rotate sun azimuth
- `F1` — Toggle wireframe view
- `F2` — Cycle terrain detail preset (`Low` -> `Medium` -> `High` -> `Ultra`)
- `Tab` — Lock / unlock mouse cursor
- `Esc` — Quit

## Roadmap
- **Stage 2:** Archetype Structure-of-Arrays (SoA) ECS, GPU-driven indirect instancing (`glMultiDrawElementsIndirect`), and frustum/occlusion culling.
- **Stage 3:** Cascaded shadow maps, glTF 2.0 skeletal animation, spatial physics/collision integration, and native plugin API over `irige/c_api.h`.
- **Stage 4:** Vulkan RHI backend drop-in, multi-threaded command recording, and asynchronous asset streaming.

## License
MIT — see [LICENSE](LICENSE).
