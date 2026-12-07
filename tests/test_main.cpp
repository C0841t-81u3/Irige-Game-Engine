#include "tests/test_harness.hpp"

#include <cstdlib>
#include <new>

#if defined(__SANITIZE_ADDRESS__)
#  define IRIGE_ASAN_ACTIVE 1
#elif defined(__has_feature)
#  if __has_feature(address_sanitizer)
#    define IRIGE_ASAN_ACTIVE 1
#  else
#    define IRIGE_ASAN_ACTIVE 0
#  endif
#else
#  define IRIGE_ASAN_ACTIVE 0
#endif

#if !IRIGE_ASAN_ACTIVE
#  if defined(__GNUC__) || defined(__clang__)
#    define IRIGE_TEST_NOINLINE __attribute__((noinline))
#  else
#    define IRIGE_TEST_NOINLINE
#  endif

IRIGE_TEST_NOINLINE void* operator new(std::size_t size) {
    if (irige::tests::g_track_allocs.load(std::memory_order_relaxed)) {
        irige::tests::g_cpp_new_allocs.fetch_add(1, std::memory_order_relaxed);
    }
    if (void* ptr = std::malloc(size == 0 ? 1 : size)) {
        return ptr;
    }
    throw std::bad_alloc();
}

IRIGE_TEST_NOINLINE void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    if (irige::tests::g_track_allocs.load(std::memory_order_relaxed)) {
        irige::tests::g_cpp_new_allocs.fetch_add(1, std::memory_order_relaxed);
    }
    return std::malloc(size == 0 ? 1 : size);
}

IRIGE_TEST_NOINLINE void operator delete(void* ptr) noexcept {
    std::free(ptr);
}

IRIGE_TEST_NOINLINE void operator delete(void* ptr, std::size_t) noexcept {
    std::free(ptr);
}

IRIGE_TEST_NOINLINE void operator delete(void* ptr, const std::nothrow_t&) noexcept {
    std::free(ptr);
}
#endif

namespace irige::tests {

void* test_imgui_alloc(std::size_t sz, void*) noexcept {
    if (g_track_allocs.load(std::memory_order_relaxed)) {
        g_imgui_allocs.fetch_add(1, std::memory_order_relaxed);
    }
    return std::malloc(sz == 0 ? 1 : sz);
}

void test_imgui_free(void* ptr, void*) noexcept {
    std::free(ptr);
}

bool GlTestContext::init(const std::filesystem::path& project_root) {
    if (!glfwInit()) {
        return false;
    }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);

    window = glfwCreateWindow(960, 640, "Irige Test Window", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        return false;
    }
    glfwMakeContextCurrent(window);

    renderer = irige::rhi::create_renderer(irige::rhi::BackendAPI::OpenGL45);
    if (!renderer) {
        shutdown();
        return false;
    }

    irige::rhi::RendererInitDesc desc{
        irige::rhi::BackendAPI::OpenGL45,
        glfwGetProcAddress,
        (project_root / "shaders" / "pbr_terrain.vert").string(),
        (project_root / "shaders" / "pbr_terrain.frag").string(),
    };
    if (!renderer->init(desc)) {
        shutdown();
        return false;
    }
    available = true;
    return true;
}

void GlTestContext::shutdown() noexcept {
    available = false;
    renderer.reset();
    if (window) {
        glfwDestroyWindow(window);
        window = nullptr;
        glfwTerminate();
    }
}

}  // namespace irige::tests

int main(int argc, char** argv) {
    namespace fs = std::filesystem;
    using namespace irige::tests;

    std::error_code ec;
    const fs::path exe_dir = (argc > 0 && argv && argv[0])
        ? fs::absolute(fs::path(argv[0]), ec).parent_path()
        : fs::current_path(ec);
    fs::path project_root = fs::current_path(ec);
    if (!fs::exists(project_root / "CMakeLists.txt", ec)) {
        project_root = exe_dir.parent_path();
    }

    if (test_arena_and_console() != 0) return 1;
    if (test_frame_profiler_and_heightmap_ffi() != 0) return 1;
    if (test_scene_hierarchy_and_terrain_clamping() != 0) return 1;
    if (test_undo_stack_unit() != 0) return 1;
    if (test_blender_keymap_unit() != 0) return 1;
    if (test_blender_bridge_headless(exe_dir, project_root) != 0) return 1;
    if (test_native_script_host_and_hot_reload(exe_dir) != 0) return 1;
    if (test_ecs_10k_cull_and_pack() != 0) return 1;
    if (test_gpu_cull_lod_headless(project_root) != 0) return 1;
    if (test_csm_sky_ibl_headless(project_root) != 0) return 1;
    if (test_scene_serialization(project_root) != 0) return 1;
    if (test_viewport_picking() != 0) return 1;
    if (test_project_manager(project_root) != 0) return 1;
    if (test_physics_spatial_hash_and_character() != 0) return 1;
    if (test_audio_engine_null_backend(project_root) != 0) return 1;
    if (test_skeletal_animation_cpu(project_root) != 0) return 1;
    if (test_two_phase_gltf_cpu_decode(project_root) != 0) return 1;
    if (test_engine_runtime_headless(exe_dir, project_root) != 0) return 1;
    if (test_game_exporter_and_standalone_runtime(exe_dir, project_root) != 0) return 1;

    GlTestContext gl;
    if (!gl.init(project_root)) {
        std::cout << "[SKIP] OpenGL 4.5 RHI/Editor tests (no display server available)\n";
        std::cout << "ALL STAGE 12 HEADLESS TESTS PASSED\n";
        return 0;
    }

    int rc = 0;
    if (test_rhi_passes(project_root, gl) != 0) rc = 1;
    if (rc == 0 && test_csm_sky_ibl_gpu(exe_dir, project_root, gl) != 0) rc = 1;
    if (rc == 0 && test_gpu_cull_lod_gpu(project_root, gl) != 0) rc = 1;
    if (rc == 0 && test_gltf_compression_and_streaming_gpu(project_root, gl) != 0) rc = 1;
    if (rc == 0 && test_editor_workspace(exe_dir, project_root, gl) != 0) rc = 1;
    if (rc == 0 && test_standalone_pipeline_backbuffer(exe_dir, project_root, gl) != 0) rc = 1;

    gl.shutdown();
    if (rc != 0) {
        return rc;
    }
    std::cout << "ALL STAGE 12 TESTS PASSED\n";
    return 0;
}
