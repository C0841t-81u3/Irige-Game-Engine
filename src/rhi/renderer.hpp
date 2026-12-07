#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <glm/glm.hpp>

#include "rhi/pbr_uniforms.hpp"

namespace irige::rhi {

/// Supported graphics backends behind the Irige RHI boundary.
enum class BackendAPI {
    OpenGL45,
    Vulkan,  // Reserved for Stage 4 Vulkan backend drop-in
};

/// Cross-tier rendering detail presets scaling from integrated GPUs to flagship hardware.
enum class QualityPreset {
    Low,
    Medium,
    High,
    Ultra,
};

/// Tightly packed 36-byte terrain vertex layout (cache-friendly across integrated and discrete GPUs).
struct MeshVertex {
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec3 biome;  // x = alpine meadow grass, y = highland ochre earth, z = basalt rock cliff
};

/// Non-owning view over contiguous indexed mesh data ready for GPU upload.
struct MeshDataView {
    std::span<const MeshVertex> vertices;
    std::span<const std::uint32_t> indices;
};

/// Per-frame uniform payload submitted to the active RHI backend.
struct FrameUniforms {
    glm::mat4 view_proj{1.0f};
    glm::mat4 view_matrix{1.0f};
    glm::mat4 inv_view_proj{1.0f};
    glm::mat4 model{1.0f};
    std::array<glm::mat4, 3> light_view_projs{glm::mat4{1.0f}, glm::mat4{1.0f}, glm::mat4{1.0f}};
    glm::vec3 cascade_splits{22.0f, 85.0f, 260.0f};
    glm::vec3 camera_pos{0.0f};
    glm::vec3 sun_dir{glm::normalize(glm::vec3{0.55f, 0.38f, -0.45f})};
    glm::vec3 sun_color{3.2f, 2.45f, 1.75f};  // Golden-hour alpine sunlight (HDR radiance)
    float fog_density{0.0042f};
    float sky_turbidity{2.2f};
    float atmosphere_density{1.0f};
    float ibl_intensity{0.85f};
    std::uint32_t shadow_map_texture{0};
    std::uint32_t brdf_lut_texture{0};
    float shadow_enabled{0.0f};
    float shadow_bias{0.0015f};
    int shadow_pcf_radius{1};
    float debug_cascades{0.0f};
};

using ProcAddressFn = void (*(*)(const char* name))();

struct RendererInitDesc {
    BackendAPI backend{BackendAPI::OpenGL45};
    ProcAddressFn proc_loader{nullptr};
    std::string vert_shader_path;
    std::string frag_shader_path;
};

struct RenderDeviceInfo {
    BackendAPI backend{BackendAPI::OpenGL45};
    std::string vendor;
    std::string renderer;
    std::string api_version;
};

/// Abstract Render Hardware Interface (RHI) boundary.
/// Application, scene, and world modules interact strictly with this interface so
/// OpenGL 4.5 DSA and future Vulkan backends remain cleanly interchangeable.
class IRenderer {
public:
    virtual ~IRenderer() = default;

    IRenderer(const IRenderer&) = delete;
    IRenderer& operator=(const IRenderer&) = delete;

    virtual bool init(const RendererInitDesc& desc) = 0;
    virtual void upload_terrain(const MeshDataView& mesh) = 0;
    virtual void set_wireframe(bool enabled) noexcept = 0;
    virtual void resize(int width, int height) noexcept = 0;

    virtual void begin_frame() noexcept = 0;
    virtual void draw_terrain(const FrameUniforms& frame) noexcept = 0;
    virtual void draw_terrain_geometry() noexcept = 0;
    virtual void begin_backbuffer_pass(int width, int height) noexcept = 0;

    [[nodiscard]] virtual std::uint32_t triangle_count() const noexcept = 0;
    [[nodiscard]] virtual std::size_t vram_bytes() const noexcept = 0;
    [[nodiscard]] virtual const RenderDeviceInfo& device_info() const noexcept = 0;

protected:
    IRenderer() = default;
};

/// OpenGL 4.5 Core Direct State Access (DSA) backend implementation.
class GLRenderer final : public IRenderer {
public:
    GLRenderer() = default;
    ~GLRenderer() override;

    bool init(const RendererInitDesc& desc) override;
    void upload_terrain(const MeshDataView& mesh) override;
    void set_wireframe(bool enabled) noexcept override;
    void resize(int width, int height) noexcept override;

    void begin_frame() noexcept override;
    void draw_terrain(const FrameUniforms& frame) noexcept override;
    void draw_terrain_geometry() noexcept override;
    void begin_backbuffer_pass(int width, int height) noexcept override;

    [[nodiscard]] std::uint32_t triangle_count() const noexcept override { return index_count_ / 3u; }
    [[nodiscard]] std::size_t vram_bytes() const noexcept override { return vram_bytes_; }
    [[nodiscard]] const RenderDeviceInfo& device_info() const noexcept override { return device_info_; }

private:
    void release_mesh() noexcept;

    std::uint32_t program_{0};
    std::uint32_t vao_{0};
    std::uint32_t vbo_{0};
    std::uint32_t ebo_{0};
    std::uint32_t index_count_{0};
    std::size_t vram_bytes_{0};
    bool wireframe_{false};
    RenderDeviceInfo device_info_{};

    int u_model_{-1};
    int u_normal_matrix_{-1};
    PbrFrameUniformLocations common_uniforms_{};
};

/// Instantiates a renderer implementation for the requested graphics API.
[[nodiscard]] std::unique_ptr<IRenderer> create_renderer(BackendAPI backend = BackendAPI::OpenGL45);

/// Returns a short display name for a quality preset.
[[nodiscard]] const char* quality_preset_name(QualityPreset preset) noexcept;

}  // namespace irige::rhi
