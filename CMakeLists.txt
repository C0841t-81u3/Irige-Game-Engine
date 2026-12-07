cmake_minimum_required(VERSION 3.20)
project(irige_engine VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING "Build configuration (Debug, Release, RelWithDebInfo, MinSizeRel)" FORCE)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# Rust core static library (crates/irige_core -> C11 ABI)
# ---------------------------------------------------------------------------
find_program(CARGO_EXECUTABLE cargo
    HINTS
        "$ENV{CARGO_HOME}/bin"
        "$ENV{USERPROFILE}/.cargo/bin"
        "$ENV{HOME}/.cargo/bin"
)
if(NOT CARGO_EXECUTABLE)
    message(FATAL_ERROR "Rust Cargo executable not found. Install Rust via https://rustup.rs and ensure 'cargo' is on PATH.")
endif()

find_program(RUSTC_EXECUTABLE rustc
    HINTS
        "$ENV{CARGO_HOME}/bin"
        "$ENV{USERPROFILE}/.cargo/bin"
        "$ENV{HOME}/.cargo/bin"
)

set(IRIGE_RUST_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/crates/irige_core/Cargo.toml")
set(IRIGE_RUST_TARGET_DIR "${CMAKE_CURRENT_BINARY_DIR}/rust-target")
set(IRIGE_RUST_PROFILE_ROOT "${IRIGE_RUST_TARGET_DIR}")
set(IRIGE_CARGO_TARGET_ARGS "")

if(WIN32 AND RUSTC_EXECUTABLE)
    execute_process(
        COMMAND "${RUSTC_EXECUTABLE}" -vV
        OUTPUT_VARIABLE IRIGE_RUSTC_INFO
        ERROR_QUIET
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    if(MINGW AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT IRIGE_RUSTC_INFO MATCHES "host: x86_64-pc-windows-gnu")
        set(IRIGE_CARGO_TARGET_ARGS --target x86_64-pc-windows-gnu)
        set(IRIGE_RUST_PROFILE_ROOT "${IRIGE_RUST_TARGET_DIR}/x86_64-pc-windows-gnu")
    elseif(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT IRIGE_RUSTC_INFO MATCHES "host: x86_64-pc-windows-msvc")
        set(IRIGE_CARGO_TARGET_ARGS --target x86_64-pc-windows-msvc)
        set(IRIGE_RUST_PROFILE_ROOT "${IRIGE_RUST_TARGET_DIR}/x86_64-pc-windows-msvc")
    endif()
endif()

if(MSVC)
    set(IRIGE_CORE_LIB_FILENAME "irige_core.lib")
else()
    set(IRIGE_CORE_LIB_FILENAME "libirige_core.a")
endif()

set(IRIGE_CORE_DEBUG_LIB "${IRIGE_RUST_PROFILE_ROOT}/debug/${IRIGE_CORE_LIB_FILENAME}")
set(IRIGE_CORE_RELEASE_LIB "${IRIGE_RUST_PROFILE_ROOT}/release/${IRIGE_CORE_LIB_FILENAME}")
set(IRIGE_CORE_ACTIVE_LIB "${IRIGE_RUST_PROFILE_ROOT}/$<IF:$<CONFIG:Debug>,debug,release>/${IRIGE_CORE_LIB_FILENAME}")

add_custom_target(irige_core_cargo ALL
    COMMAND "${CARGO_EXECUTABLE}" build
        --manifest-path "${IRIGE_RUST_MANIFEST}"
        --target-dir "${IRIGE_RUST_TARGET_DIR}"
        ${IRIGE_CARGO_TARGET_ARGS}
        --profile "$<IF:$<CONFIG:Debug>,dev,release>"
    BYPRODUCTS "${IRIGE_CORE_ACTIVE_LIB}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Building Rust static library irige_core ($<CONFIG>)"
    VERBATIM
)

add_library(irige_core STATIC IMPORTED GLOBAL)
add_dependencies(irige_core irige_core_cargo)
set_target_properties(irige_core PROPERTIES
    IMPORTED_LOCATION "${IRIGE_CORE_RELEASE_LIB}"
    IMPORTED_LOCATION_DEBUG "${IRIGE_CORE_DEBUG_LIB}"
    IMPORTED_LOCATION_RELEASE "${IRIGE_CORE_RELEASE_LIB}"
    IMPORTED_LOCATION_RELWITHDEBINFO "${IRIGE_CORE_RELEASE_LIB}"
    IMPORTED_LOCATION_MINSIZEREL "${IRIGE_CORE_RELEASE_LIB}"
)

if(WIN32)
    target_link_libraries(irige_core INTERFACE
        ws2_32
        userenv
        bcrypt
        ntdll
        advapi32
        kernel32
    )
elseif(APPLE)
    find_package(Threads REQUIRED)
    target_link_libraries(irige_core INTERFACE
        "-framework Security"
        "-framework CoreFoundation"
        Threads::Threads
        ${CMAKE_DL_LIBS}
        m
    )
else()
    find_package(Threads REQUIRED)
    target_link_libraries(irige_core INTERFACE
        Threads::Threads
        ${CMAKE_DL_LIBS}
        m
    )
endif()

# ---------------------------------------------------------------------------
# Third-party C/C++ dependencies
# ---------------------------------------------------------------------------
include(FetchContent)

# GLFW 3.4 - Windowing, input, and OpenGL context creation
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG        3.4
    GIT_SHALLOW    TRUE
)

# GLM 1.0.1 - Header-only SIMD-friendly 3D math
FetchContent_Declare(
    glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG        1.0.1
    GIT_SHALLOW    TRUE
)

# Dear ImGui (docking branch) - Editor UI & Docking
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        docking
    GIT_SHALLOW    TRUE
)

# cgltf v1.15 - Single-header glTF 2.0 / GLB parser
FetchContent_Declare(
    cgltf
    GIT_REPOSITORY https://github.com/jkuhlmann/cgltf.git
    GIT_TAG        v1.15
    GIT_SHALLOW    TRUE
)

# stb (pinned commit) - Image decoding (stb_image.h)
FetchContent_Declare(
    stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG        6b5799bae8a1fe3792691ef4b72ae26434c3e799
)

# ImGuizmo (pinned commit) - Interactive 3D viewport gizmos
FetchContent_Declare(
    imguizmo
    GIT_REPOSITORY https://github.com/CedricGuillemet/ImGuizmo.git
    GIT_TAG        5b473bc30438dc128520b90b688745bca85c4a91
    SOURCE_SUBDIR  src
)

# miniaudio 0.11.26 - Cross-platform 3D spatial audio mixer & asset decoders
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(
    miniaudio
    URL           https://github.com/mackron/miniaudio/archive/refs/tags/0.11.26.tar.gz
    URL_HASH      SHA256=838ba55a21c9142adf7b76bdc4351e5cd8b7ae128f46b25ec25f94ae9969c600
    SOURCE_SUBDIR extras
)

FetchContent_MakeAvailable(glfw glm imgui cgltf stb imguizmo miniaudio)

find_package(OpenGL REQUIRED)

add_library(irige_asset_deps STATIC
    src/third_party/asset_deps.c
)
target_include_directories(irige_asset_deps SYSTEM PUBLIC
    "${cgltf_SOURCE_DIR}"
    "${stb_SOURCE_DIR}"
)
if(MSVC)
    target_compile_options(irige_asset_deps PRIVATE /W0)
else()
    target_compile_options(irige_asset_deps PRIVATE -w)
endif()

add_library(irige_audio_deps STATIC
    src/third_party/audio_deps.c
)
set_target_properties(irige_audio_deps PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
)
target_include_directories(irige_audio_deps SYSTEM PUBLIC
    "${miniaudio_SOURCE_DIR}"
    "${stb_SOURCE_DIR}"
)
if(MSVC)
    target_compile_options(irige_audio_deps PRIVATE /W0)
else()
    target_compile_options(irige_audio_deps PRIVATE -w)
endif()
if(WIN32)
    target_link_libraries(irige_audio_deps PUBLIC ole32 winmm user32)
elseif(APPLE)
    find_package(Threads REQUIRED)
    target_link_libraries(irige_audio_deps PUBLIC
        "-framework CoreAudio"
        "-framework AudioToolbox"
        "-framework AudioUnit"
        "-framework CoreFoundation"
        Threads::Threads
        ${CMAKE_DL_LIBS}
        m
    )
else()
    find_package(Threads REQUIRED)
    target_link_libraries(irige_audio_deps PUBLIC
        Threads::Threads
        ${CMAKE_DL_LIBS}
        m
    )
endif()

add_library(imgui STATIC
    "${imgui_SOURCE_DIR}/imgui.cpp"
    "${imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp"
)

target_include_directories(imgui SYSTEM PUBLIC
    "${imgui_SOURCE_DIR}"
    "${imgui_SOURCE_DIR}/backends"
)

target_link_libraries(imgui PUBLIC
    glfw
    OpenGL::GL
)
if(NOT WIN32)
    target_link_libraries(imgui PUBLIC ${CMAKE_DL_LIBS})
endif()

add_library(imguizmo STATIC
    "${imguizmo_SOURCE_DIR}/src/ImGuizmo.cpp"
)
target_include_directories(imguizmo SYSTEM PUBLIC
    "${imguizmo_SOURCE_DIR}/src"
)
target_link_libraries(imguizmo PUBLIC
    imgui
)
if(MSVC)
    target_compile_options(imguizmo PRIVATE /W0)
else()
    target_compile_options(imguizmo PRIVATE -w)
endif()

# ---------------------------------------------------------------------------
# Editor-free Runtime Static Library (`irige_runtime_lib` - Zero ImGui / ImGuizmo)
# ---------------------------------------------------------------------------
set(IRIGE_RUNTIME_SOURCES
    src/animation/animation_player.cpp
    src/assets/asset_streamer.cpp
    src/assets/asset_streamer_worker.cpp
    src/assets/gltf_cpu_decode.cpp
    src/assets/gltf_gpu_upload.cpp
    src/assets/gltf_skeleton_import.cpp
    src/assets/gltf_texture_decode.cpp
    src/audio/audio_engine.cpp
    src/audio/audio_playback.cpp
    src/rhi/framebuffer.cpp
    src/rhi/gl_loader.cpp
    src/rhi/gpu_cull_pass.cpp
    src/rhi/ibl_pass.cpp
    src/rhi/instanced_pass.cpp
    src/rhi/mesh_library.cpp
    src/rhi/mesh_pass.cpp
    src/rhi/pbr_uniforms.cpp
    src/rhi/render_pipeline.cpp
    src/rhi/render_pipeline_assets.cpp
    src/rhi/render_pipeline_passes.cpp
    src/rhi/render_pipeline_shadows.cpp
    src/rhi/renderer.cpp
    src/rhi/shader_utils.cpp
    src/rhi/shadow_pass.cpp
    src/rhi/sky_pass.cpp
    src/rhi/texture.cpp
    src/runtime/engine_runtime.cpp
    src/runtime/runtime_animation.cpp
    src/runtime/runtime_character_controller.cpp
    src/runtime/runtime_scripts_bridge.cpp
    src/runtime/runtime_simulation.cpp
    src/scene/picking.cpp
    src/scene/project_manifest.cpp
    src/scene/scene.cpp
    src/scene/scene_parse_helpers.cpp
    src/scene/scene_reader.cpp
    src/scene/scene_writer.cpp
    src/scripting/native_library_loader.cpp
    src/scripting/native_script_host.cpp
    src/world/terrain.cpp
)

add_library(irige_runtime_lib STATIC
    ${IRIGE_RUNTIME_SOURCES}
)

target_include_directories(irige_runtime_lib PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(irige_runtime_lib PUBLIC
    irige_core
    irige_asset_deps
    irige_audio_deps
    glm::glm
    OpenGL::GL
)
if(NOT WIN32)
    target_link_libraries(irige_runtime_lib PUBLIC ${CMAKE_DL_LIBS})
endif()

if(MSVC)
    target_compile_options(irige_runtime_lib PRIVATE /W4)
else()
    target_compile_options(irige_runtime_lib PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# Standalone Game Player Executable (`irige_runtime` - Zero Editor UI)
# ---------------------------------------------------------------------------
add_executable(irige_runtime
    src/runtime/runtime_main.cpp
)

target_link_libraries(irige_runtime PRIVATE
    irige_runtime_lib
    glfw
)

if(MSVC)
    target_compile_options(irige_runtime PRIVATE /W4)
else()
    target_compile_options(irige_runtime PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# Editor Executable Target (`irige_engine`)
# ---------------------------------------------------------------------------
set(IRIGE_EDITOR_SOURCES
    src/editor/blender_bridge_service.cpp
    src/editor/editor_app.cpp
    src/editor/editor_menu_toolbar.cpp
    src/editor/editor_scene_actions.cpp
    src/editor/game_exporter.cpp
    src/editor/panels/asset_browser_tab.cpp
    src/editor/panels/asset_console_panel.cpp
    src/editor/panels/console_tab.cpp
    src/editor/panels/inspector_media_sections.cpp
    src/editor/panels/inspector_panel.cpp
    src/editor/panels/inspector_world_sections.cpp
    src/editor/panels/profiler_vram_tab.cpp
    src/editor/panels/scene_tree_panel.cpp
    src/editor/panels/viewport_blender_ux.cpp
    src/editor/panels/viewport_panel.cpp
    src/editor/project_manager.cpp
    src/editor/project_scaffolder.cpp
    src/editor/scene_file_dialog.cpp
    src/editor/theme.cpp
    src/editor/undo_stack.cpp
)

add_executable(irige_engine
    src/main.cpp
    ${IRIGE_EDITOR_SOURCES}
)

target_link_libraries(irige_engine PRIVATE
    irige_runtime_lib
    imgui
    imguizmo
    glfw
)

if(MSVC)
    target_compile_options(irige_engine PRIVATE /W4)
else()
    target_compile_options(irige_engine PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Copy GLSL shaders and runtime assets next to the compiled executable after every build
add_custom_command(TARGET irige_engine POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        "$<TARGET_FILE_DIR:irige_engine>/shaders"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets"
        "$<TARGET_FILE_DIR:irige_engine>/assets"
    COMMENT "Copying GLSL shaders and assets to build output directory"
)

# ---------------------------------------------------------------------------
# Example Native Scripts (Rust cdylib + C++20 shared library)
# ---------------------------------------------------------------------------
add_subdirectory(examples/scripts/cpp_camera_bob)

if(WIN32)
    set(IRIGE_RUST_DAY_CYCLE_FILENAME "rust_day_cycle.dll")
elseif(APPLE)
    set(IRIGE_RUST_DAY_CYCLE_FILENAME "librust_day_cycle.dylib")
else()
    set(IRIGE_RUST_DAY_CYCLE_FILENAME "librust_day_cycle.so")
endif()

set(IRIGE_RUST_DAY_CYCLE_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/examples/scripts/rust_day_cycle/Cargo.toml")
set(IRIGE_RUST_DAY_CYCLE_ACTIVE_LIB
    "${IRIGE_RUST_PROFILE_ROOT}/$<IF:$<CONFIG:Debug>,debug,release>/${IRIGE_RUST_DAY_CYCLE_FILENAME}"
)

add_custom_target(rust_day_cycle_script ALL
    COMMAND "${CARGO_EXECUTABLE}" build
        --manifest-path "${IRIGE_RUST_DAY_CYCLE_MANIFEST}"
        --target-dir "${IRIGE_RUST_TARGET_DIR}"
        ${IRIGE_CARGO_TARGET_ARGS}
        --profile "$<IF:$<CONFIG:Debug>,dev,release>"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:irige_engine>/scripts"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${IRIGE_RUST_DAY_CYCLE_ACTIVE_LIB}"
        "$<TARGET_FILE_DIR:irige_engine>/scripts/${IRIGE_RUST_DAY_CYCLE_FILENAME}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Building Rust native script rust_day_cycle ($<CONFIG>)"
    VERBATIM
)

# ---------------------------------------------------------------------------
# Automated Stage 2 C++ / RHI / Scripting Tests
# ---------------------------------------------------------------------------
include(CTest)
if(BUILD_TESTING)
    add_executable(irige_tests
        tests/test_assets_streaming.cpp
        tests/test_audio_animation.cpp
        tests/test_blender_bridge.cpp
        tests/test_csm_sky_ibl.cpp
        tests/test_editor_features.cpp
        tests/test_editor_runtime.cpp
        tests/test_editor_workspace.cpp
        tests/test_gpu_cull_lod.cpp
        tests/test_main.cpp
        tests/test_physics_ecs.cpp
        tests/test_rhi_passes.cpp
        tests/test_scene_serialization.cpp
        tests/test_scripting_tools.cpp
        ${IRIGE_EDITOR_SOURCES}
    )
    target_include_directories(irige_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

    target_link_libraries(irige_tests PRIVATE
        irige_runtime_lib
        imgui
        imguizmo
        glfw
    )

    if(MSVC)
        target_compile_options(irige_tests PRIVATE /W4)
    else()
        target_compile_options(irige_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()

    add_library(irige_bad_abi_fixture SHARED tests/bad_abi_script.cpp)
    add_library(irige_missing_entry_fixture SHARED tests/missing_entry_script.cpp)
    add_library(irige_ecs_script_fixture SHARED tests/ecs_script_fixture.cpp)
    add_library(irige_audio_script_fixture SHARED tests/audio_script_fixture.cpp)
    add_library(irige_anim_script_fixture SHARED tests/anim_script_fixture.cpp)
    foreach(fixture_target IN ITEMS irige_bad_abi_fixture irige_missing_entry_fixture irige_ecs_script_fixture irige_audio_script_fixture irige_anim_script_fixture)
        target_include_directories(${fixture_target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
        set_target_properties(${fixture_target} PROPERTIES
            LIBRARY_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:irige_tests>/fixtures"
            RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:irige_tests>/fixtures"
            LIBRARY_OUTPUT_DIRECTORY_DEBUG "$<TARGET_FILE_DIR:irige_tests>/fixtures"
            RUNTIME_OUTPUT_DIRECTORY_DEBUG "$<TARGET_FILE_DIR:irige_tests>/fixtures"
            LIBRARY_OUTPUT_DIRECTORY_RELEASE "$<TARGET_FILE_DIR:irige_tests>/fixtures"
            RUNTIME_OUTPUT_DIRECTORY_RELEASE "$<TARGET_FILE_DIR:irige_tests>/fixtures"
            LIBRARY_OUTPUT_DIRECTORY_RELWITHDEBINFO "$<TARGET_FILE_DIR:irige_tests>/fixtures"
            RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "$<TARGET_FILE_DIR:irige_tests>/fixtures"
            LIBRARY_OUTPUT_DIRECTORY_MINSIZEREL "$<TARGET_FILE_DIR:irige_tests>/fixtures"
            RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "$<TARGET_FILE_DIR:irige_tests>/fixtures"
        )
        if(WIN32)
            set_target_properties(${fixture_target} PROPERTIES PREFIX "")
        endif()
        if(MSVC)
            target_compile_options(${fixture_target} PRIVATE /W4)
        else()
            target_compile_options(${fixture_target} PRIVATE -Wall -Wextra -Wpedantic)
        endif()
    endforeach()

    add_dependencies(irige_tests
        irige_engine
        irige_runtime
        cpp_camera_bob
        rust_day_cycle_script
        irige_bad_abi_fixture
        irige_missing_entry_fixture
        irige_ecs_script_fixture
        irige_audio_script_fixture
        irige_anim_script_fixture
    )
    add_test(NAME irige_stage2_tests COMMAND irige_tests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
endif()

