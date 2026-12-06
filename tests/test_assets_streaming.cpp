#include "tests/test_harness.hpp"

#include <chrono>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "assets/asset_streamer.hpp"
#include "assets/gltf_importer.hpp"
#include "rhi/gl_loader.hpp"
#include "rhi/texture.hpp"

namespace irige::tests {

int test_two_phase_gltf_cpu_decode(const std::filesystem::path& project_root) {
    namespace fs = std::filesystem;
    std::error_code ec;

    irige::assets::CpuMeshModel pillar_cpu;
    irige::assets::CpuMeshModel char_cpu;
    std::string pillar_err;
    std::string char_err;
    bool pillar_ok = false;
    bool char_ok = false;

    std::thread worker([&]() {
        pillar_ok = irige::assets::GltfImporter::load_cpu_model(
            project_root / "assets" / "models" / "sample_pillar.glb", pillar_cpu, pillar_err);
        char_ok = irige::assets::GltfImporter::load_cpu_model(
            project_root / "assets" / "models" / "sample_character.glb", char_cpu, char_err);
    });
    worker.join();

    IRIGE_CHECK(pillar_ok);
    IRIGE_CHECK(pillar_cpu.is_valid());
    IRIGE_CHECK(!pillar_cpu.has_skin);
    IRIGE_CHECK(pillar_cpu.total_triangles == 32u);
    IRIGE_CHECK(pillar_cpu.textures.size() == 3u);
    IRIGE_CHECK(pillar_cpu.textures[0].width == 64 && pillar_cpu.textures[0].height == 64);
    IRIGE_CHECK(pillar_cpu.textures[0].rgba_pixels.size() == 64u * 64u * 4u);

    IRIGE_CHECK(char_ok);
    IRIGE_CHECK(char_cpu.is_valid());
    IRIGE_CHECK(char_cpu.is_skinned());
    IRIGE_CHECK(char_cpu.total_triangles == 108u);
    IRIGE_CHECK(char_cpu.skeleton.bone_count() == 8u);
    IRIGE_CHECK(char_cpu.skeleton.clips.size() == 2u);
    IRIGE_CHECK(char_cpu.textures.size() == 1u);

    irige::assets::CpuMeshModel downscaled_cpu;
    std::string ds_err;
    IRIGE_CHECK(irige::assets::GltfImporter::load_cpu_model(
        project_root / "assets" / "models" / "sample_pillar.glb", downscaled_cpu, ds_err, 16));
    IRIGE_CHECK(downscaled_cpu.textures.size() == 3u);
    for (const auto& tex : downscaled_cpu.textures) {
        IRIGE_CHECK(tex.width == 16 && tex.height == 16);
        IRIGE_CHECK(tex.rgba_pixels.size() == 16u * 16u * 4u);
    }

    irige::assets::CpuMeshModel bad_cpu;
    IRIGE_CHECK(!irige::assets::GltfImporter::load_cpu_model(
        project_root / "assets" / "models" / "nonexistent_cpu_test.glb", bad_cpu, ds_err));
    IRIGE_CHECK(!ds_err.empty());

    const fs::path corrupt_cpu = fs::temp_directory_path(ec) / "irige_cpu_corrupt.glb";
    {
        std::ofstream ofs(corrupt_cpu, std::ios::binary);
        ofs << "corrupt_glb_data";
    }
    IRIGE_CHECK(!irige::assets::GltfImporter::load_cpu_model(corrupt_cpu, bad_cpu, ds_err));
    fs::remove(corrupt_cpu, ec);

    std::cout << "[PASS] test_two_phase_gltf_cpu_decode\n";
    return 0;
}

int test_gltf_compression_and_streaming_gpu(
    const std::filesystem::path& project_root,
    GlTestContext& gl) {
    if (!gl.available) {
        std::cout << "[SKIP] test_gltf_compression_and_streaming_gpu\n";
        return 0;
    }

    namespace fs = std::filesystem;
    std::error_code ec;
    while (irige::rhi::gl::GetError() != GL_NO_ERROR) {}

    // GPU Texture Compression (BC7/DXT5) + Driver VRAM + Live Mipmap Bias
    const auto caps = irige::rhi::probe_texture_compression_caps();
    std::vector<std::uint8_t> rgba_64(64u * 64u * 4u, 0u);
    for (std::size_t y = 0u; y < 64u; ++y) {
        for (std::size_t x = 0u; x < 64u; ++x) {
            const std::size_t idx = (y * 64u + x) * 4u;
            rgba_64[idx + 0u] = static_cast<std::uint8_t>((x * 4u) & 0xFFu);
            rgba_64[idx + 1u] = static_cast<std::uint8_t>((y * 4u) & 0xFFu);
            rgba_64[idx + 2u] = static_cast<std::uint8_t>(((x ^ y) * 4u) & 0xFFu);
            rgba_64[idx + 3u] = 255u;
        }
    }

    irige::rhi::TextureBudgetConfig uncomp_cfg{};
    uncomp_cfg.enable_compression = false;
    uncomp_cfg.quality = irige::rhi::TextureQuality::Ultra;

    irige::rhi::Texture2D tex_uncomp;
    IRIGE_CHECK(tex_uncomp.create_rgba8(
        64, 64, rgba_64.data(), true, true,
        GL_REPEAT, GL_REPEAT, GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR,
        &uncomp_cfg, &caps));
    IRIGE_CHECK(!tex_uncomp.is_compressed());
    IRIGE_CHECK(tex_uncomp.mip_levels() == 7);
    IRIGE_CHECK(tex_uncomp.base_level() == 0);
    IRIGE_CHECK(tex_uncomp.vram_bytes() == 21844u);

    irige::rhi::TextureBudgetConfig comp_cfg{};
    comp_cfg.enable_compression = true;
    comp_cfg.quality = irige::rhi::TextureQuality::Low;

    irige::rhi::Texture2D tex_comp;
    IRIGE_CHECK(tex_comp.create_rgba8(
        64, 64, rgba_64.data(), true, true,
        GL_REPEAT, GL_REPEAT, GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR,
        &comp_cfg, &caps));
    IRIGE_CHECK(tex_comp.mip_levels() == 7);
    IRIGE_CHECK(tex_comp.base_level() == 2);

    if (caps.preferred != irige::rhi::TextureCompressionFormat::Uncompressed) {
        IRIGE_CHECK(tex_comp.is_compressed());
        IRIGE_CHECK(tex_comp.vram_bytes() > 0u);
        IRIGE_CHECK(tex_comp.vram_bytes() < tex_uncomp.vram_bytes());
    }

    GLint gl_compressed = -1;
    irige::rhi::gl::GetTextureLevelParameteriv(
        tex_comp.handle(), 0, GL_TEXTURE_COMPRESSED, &gl_compressed);
    if (caps.preferred != irige::rhi::TextureCompressionFormat::Uncompressed) {
        IRIGE_CHECK(gl_compressed == 1);
    }

    tex_comp.apply_mip_bias(irige::rhi::mip_bias_for_quality(irige::rhi::TextureQuality::Ultra));
    IRIGE_CHECK(tex_comp.base_level() == 0);
    tex_comp.apply_mip_bias(irige::rhi::mip_bias_for_quality(irige::rhi::TextureQuality::Low));
    IRIGE_CHECK(tex_comp.base_level() == 2);
    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);

    irige::assets::CpuMeshModel cpu_pillar;
    std::string cpu_err;
    IRIGE_CHECK(irige::assets::GltfImporter::load_cpu_model(
        project_root / "assets" / "models" / "sample_pillar.glb", cpu_pillar, cpu_err));
    irige::assets::GpuMeshModel gpu_comp_pillar;
    irige::assets::GpuMeshModel gpu_uncomp_pillar;
    IRIGE_CHECK(irige::assets::GltfImporter::upload_cpu_model(
        cpu_pillar, gpu_comp_pillar, cpu_err, comp_cfg, &caps));
    IRIGE_CHECK(irige::assets::GltfImporter::upload_cpu_model(
        cpu_pillar, gpu_uncomp_pillar, cpu_err, uncomp_cfg, &caps));
    if (caps.preferred != irige::rhi::TextureCompressionFormat::Uncompressed) {
        IRIGE_CHECK(gpu_comp_pillar.total_vram_bytes < gpu_uncomp_pillar.total_vram_bytes);
    }
    gpu_comp_pillar.destroy();
    gpu_uncomp_pillar.destroy();
    tex_comp.destroy();
    tex_uncomp.destroy();

    // AssetStreamer async worker, deduplication, error handling & zero-alloc idle polling
    const fs::path pillar_path = project_root / "assets" / "models" / "sample_pillar.glb";
    const fs::path char_path = project_root / "assets" / "models" / "sample_character.glb";
    const fs::path missing_path = project_root / "assets" / "models" / "missing_stream_test.glb";
    const fs::path corrupt_stream = fs::temp_directory_path(ec) / "irige_stream_corrupt.glb";
    {
        std::ofstream ofs(corrupt_stream, std::ios::binary);
        ofs << "invalid_glb_stream_bytes";
    }

    irige::assets::AssetStreamer streamer;
    IRIGE_CHECK(streamer.is_running());

    irige::rhi::TextureBudgetConfig stream_budget{};
    stream_budget.enable_compression = true;
    stream_budget.quality = irige::rhi::TextureQuality::Medium;

    IRIGE_CHECK(streamer.request_model(pillar_path.string(), stream_budget));
    IRIGE_CHECK(streamer.request_model(pillar_path.string(), stream_budget));
    IRIGE_CHECK(streamer.request_model(pillar_path.string(), stream_budget));
    IRIGE_CHECK(streamer.total_requests_enqueued() == 1u);

    IRIGE_CHECK(streamer.request_model(char_path.string(), stream_budget));
    IRIGE_CHECK(streamer.request_model(missing_path.string(), stream_budget));
    IRIGE_CHECK(streamer.request_model(corrupt_stream.string(), stream_budget));
    IRIGE_CHECK(streamer.total_requests_enqueued() == 4u);

    IRIGE_CHECK(streamer.pump_gpu_uploads(0u) == 0u);

    const std::size_t drained = streamer.flush_pending();
    IRIGE_CHECK(drained == 2u);
    IRIGE_CHECK(streamer.pending_count() == 0u);
    IRIGE_CHECK(streamer.uploaded_count() == 2u);
    IRIGE_CHECK(streamer.failed_count() == 2u);

    IRIGE_CHECK(streamer.query_status(pillar_path.string()) == irige::assets::StreamStatus::Uploaded);
    IRIGE_CHECK(streamer.query_status(char_path.string()) == irige::assets::StreamStatus::Uploaded);
    IRIGE_CHECK(streamer.query_status(missing_path.string()) == irige::assets::StreamStatus::Failed);
    IRIGE_CHECK(streamer.query_status(corrupt_stream.string()) == irige::assets::StreamStatus::Failed);
    IRIGE_CHECK(!streamer.query_error(missing_path.string()).empty());

    const auto* up_pillar = streamer.find_uploaded_model(pillar_path.string());
    const auto* up_char = streamer.find_uploaded_model(char_path.string());
    IRIGE_CHECK(up_pillar != nullptr && up_pillar->total_triangles == 32u);
    IRIGE_CHECK(up_char != nullptr && up_char->is_skinned() && up_char->total_triangles == 108u);

    IRIGE_CHECK(streamer.request_model(pillar_path.string(), stream_budget));
    IRIGE_CHECK(streamer.total_requests_enqueued() == 4u);
    IRIGE_CHECK(streamer.pending_count() == 0u);

    g_cpp_new_allocs.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    for (int i = 0; i < 20; ++i) {
        IRIGE_CHECK(streamer.pump_gpu_uploads(1u) == 0u);
    }
    g_track_allocs.store(false, std::memory_order_relaxed);
    IRIGE_CHECK(g_cpp_new_allocs.load(std::memory_order_relaxed) == 0);

    streamer.shutdown();
    IRIGE_CHECK(!streamer.is_running());
    IRIGE_CHECK(irige::rhi::gl::GetError() == GL_NO_ERROR);
    fs::remove(corrupt_stream, ec);

    std::cout << "[PASS] test_gltf_compression_and_streaming_gpu\n";
    return 0;
}

}  // namespace irige::tests
