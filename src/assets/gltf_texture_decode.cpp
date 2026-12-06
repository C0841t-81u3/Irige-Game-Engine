#include "assets/gltf_importer_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>

#include <stb_image.h>

#include "rhi/gl_loader.hpp"

namespace irige::assets::detail {

namespace {

GLenum gl_wrap_from_gltf(cgltf_int wrap) noexcept {
    switch (wrap) {
        case 33071: return ::GL_CLAMP_TO_EDGE;
        case 33648: return ::GL_MIRRORED_REPEAT;
        case 10497:
        default:    return ::GL_REPEAT;
    }
}

}  // namespace

void downscale_rgba8_box(
    const std::uint8_t* src,
    int src_w,
    int src_h,
    int max_dim,
    std::vector<std::uint8_t>& out_pixels,
    int& out_w,
    int& out_h) {
    if (max_dim <= 0 || (src_w <= max_dim && src_h <= max_dim)) {
        out_w = src_w;
        out_h = src_h;
        const std::size_t bytes =
            static_cast<std::size_t>(src_w) * static_cast<std::size_t>(src_h) * 4u;
        out_pixels.assign(src, src + bytes);
        return;
    }

    if (src_w >= src_h) {
        out_w = max_dim;
        out_h = std::max(1, static_cast<int>(std::llround(
            static_cast<double>(src_h) * static_cast<double>(max_dim) / static_cast<double>(src_w))));
    } else {
        out_h = max_dim;
        out_w = std::max(1, static_cast<int>(std::llround(
            static_cast<double>(src_w) * static_cast<double>(max_dim) / static_cast<double>(src_h))));
    }

    out_pixels.resize(static_cast<std::size_t>(out_w) * static_cast<std::size_t>(out_h) * 4u);
    const double scale_x = static_cast<double>(src_w) / static_cast<double>(out_w);
    const double scale_y = static_cast<double>(src_h) / static_cast<double>(out_h);

    for (int y = 0; y < out_h; ++y) {
        const int sy0 = std::clamp(
            static_cast<int>(std::floor(static_cast<double>(y) * scale_y)), 0, src_h - 1);
        const int sy1 = std::clamp(
            static_cast<int>(std::ceil(static_cast<double>(y + 1) * scale_y)), sy0 + 1, src_h);
        for (int x = 0; x < out_w; ++x) {
            const int sx0 = std::clamp(
                static_cast<int>(std::floor(static_cast<double>(x) * scale_x)), 0, src_w - 1);
            const int sx1 = std::clamp(
                static_cast<int>(std::ceil(static_cast<double>(x + 1) * scale_x)), sx0 + 1, src_w);

            std::uint64_t sum_r = 0u;
            std::uint64_t sum_g = 0u;
            std::uint64_t sum_b = 0u;
            std::uint64_t sum_a = 0u;
            std::uint64_t count = 0u;

            for (int sy = sy0; sy < sy1; ++sy) {
                const std::size_t row_off =
                    static_cast<std::size_t>(sy) * static_cast<std::size_t>(src_w) * 4u;
                for (int sx = sx0; sx < sx1; ++sx) {
                    const std::size_t off = row_off + static_cast<std::size_t>(sx) * 4u;
                    sum_r += src[off + 0u];
                    sum_g += src[off + 1u];
                    sum_b += src[off + 2u];
                    sum_a += src[off + 3u];
                    ++count;
                }
            }

            const std::size_t dst_off =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(out_w) +
                 static_cast<std::size_t>(x)) * 4u;
            const std::uint64_t half = count / 2u;
            out_pixels[dst_off + 0u] = static_cast<std::uint8_t>((sum_r + half) / count);
            out_pixels[dst_off + 1u] = static_cast<std::uint8_t>((sum_g + half) / count);
            out_pixels[dst_off + 2u] = static_cast<std::uint8_t>((sum_b + half) / count);
            out_pixels[dst_off + 3u] = static_cast<std::uint8_t>((sum_a + half) / count);
        }
    }
}

int decode_or_reuse_cpu_texture(
    const cgltf_texture_view& tex_view,
    bool srgb,
    const std::filesystem::path& base_dir,
    int max_texture_dim,
    std::vector<CachedTexKey>& cache,
    std::vector<CpuTextureData>& out_textures) {
    if (!tex_view.texture || !tex_view.texture->image) {
        return -1;
    }
    const cgltf_image* img = tex_view.texture->image;
    const GLenum wrap_s = tex_view.texture->sampler
        ? gl_wrap_from_gltf(tex_view.texture->sampler->wrap_s)
        : ::GL_REPEAT;
    const GLenum wrap_t = tex_view.texture->sampler
        ? gl_wrap_from_gltf(tex_view.texture->sampler->wrap_t)
        : ::GL_REPEAT;

    for (const auto& entry : cache) {
        if (entry.image == img && entry.srgb == srgb && entry.wrap_s == wrap_s && entry.wrap_t == wrap_t) {
            return entry.tex_index;
        }
    }

    int w = 0;
    int h = 0;
    int comp = 0;
    stbi_uc* pixels = nullptr;

    if (img->buffer_view && img->buffer_view->buffer && img->buffer_view->buffer->data) {
        const std::uint8_t* ptr = cgltf_buffer_view_data(img->buffer_view);
        if (ptr && img->buffer_view->size > 0 &&
            img->buffer_view->size <= static_cast<cgltf_size>(std::numeric_limits<int>::max())) {
            pixels = stbi_load_from_memory(ptr, static_cast<int>(img->buffer_view->size), &w, &h, &comp, 4);
        }
    } else if (img->uri && img->uri[0] != '\0') {
        if (std::strncmp(img->uri, "data:", 5) == 0) {
            const char* comma = std::strchr(img->uri, ',');
            if (comma && std::strstr(img->uri, ";base64") != nullptr && comma > img->uri) {
                const char* b64 = comma + 1;
                const std::size_t b64_len = std::strlen(b64);
                const std::size_t approx_bytes = (b64_len / 4u) * 3u + 4u;
                void* decoded = nullptr;
                cgltf_options opts{};
                if (cgltf_load_buffer_base64(&opts, approx_bytes, b64, &decoded) == cgltf_result_success && decoded) {
                    pixels = stbi_load_from_memory(
                        static_cast<const stbi_uc*>(decoded),
                        static_cast<int>(approx_bytes),
                        &w, &h, &comp, 4);
                    std::free(decoded);
                }
            }
        } else {
            std::string uri_copy(img->uri);
            cgltf_decode_uri(uri_copy.data());
            const std::filesystem::path img_path = base_dir / std::filesystem::path(uri_copy.c_str());
            pixels = stbi_load(img_path.string().c_str(), &w, &h, &comp, 4);
        }
    }

    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) {
            stbi_image_free(pixels);
        }
        return -1;
    }

    CpuTextureData tex_data{};
    tex_data.srgb = srgb;
    tex_data.wrap_s = wrap_s;
    tex_data.wrap_t = wrap_t;
    downscale_rgba8_box(
        pixels, w, h, max_texture_dim, tex_data.rgba_pixels, tex_data.width, tex_data.height);
    stbi_image_free(pixels);

    const int new_idx = static_cast<int>(out_textures.size());
    out_textures.push_back(std::move(tex_data));
    cache.push_back(CachedTexKey{img, srgb, wrap_s, wrap_t, new_idx});
    return new_idx;
}

}  // namespace irige::assets::detail
