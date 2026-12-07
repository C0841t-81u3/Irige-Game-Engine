#include "rhi/mesh_library.hpp"

#include <cmath>
#include <cstddef>
#include <vector>

#include "rhi/gl_loader.hpp"

namespace irige::rhi {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

struct MeshBuilder {
    std::vector<MeshLibVertex> vertices;
    std::vector<std::uint32_t> indices;

    SubMeshDesc begin_submesh() const noexcept {
        SubMeshDesc desc{};
        desc.base_vertex = static_cast<std::int32_t>(vertices.size());
        desc.first_index = static_cast<std::uint32_t>(indices.size());
        return desc;
    }

    void end_submesh(SubMeshDesc& desc) const noexcept {
        desc.index_count = static_cast<std::uint32_t>(indices.size()) - desc.first_index;
    }

    void push_flat_tri(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, std::int32_t base_v) {
        const glm::vec3 e1 = b - a;
        const glm::vec3 e2 = c - a;
        const glm::vec3 cross_n = glm::cross(e1, e2);
        const float len = glm::length(cross_n);
        const glm::vec3 n = (len > 1e-6f) ? (cross_n / len) : glm::vec3{0.0f, 1.0f, 0.0f};

        const auto idx0 = static_cast<std::uint32_t>(static_cast<std::int32_t>(vertices.size()) - base_v);
        vertices.push_back(MeshLibVertex{a, n});
        vertices.push_back(MeshLibVertex{b, n});
        vertices.push_back(MeshLibVertex{c, n});
        indices.push_back(idx0);
        indices.push_back(idx0 + 1u);
        indices.push_back(idx0 + 2u);
    }

    void push_flat_quad(
        const glm::vec3& a,
        const glm::vec3& b,
        const glm::vec3& c,
        const glm::vec3& d,
        std::int32_t base_v) {
        push_flat_tri(a, b, c, base_v);
        push_flat_tri(a, c, d, base_v);
    }
};

// Mesh 0: Smooth Pawn / Capsule (base at y = 0.0, top at y = 2.0, radius = 0.46)
void build_capsule(MeshBuilder& mb, SubMeshDesc& desc, int slices, int cap_rings) {
    desc = mb.begin_submesh();
    constexpr float kRadius = 0.46f;
    constexpr float kBodyLow = kRadius;
    constexpr float kBodyHigh = 2.0f - kRadius;

    struct RingSpec {
        float y;
        float r;
        float ny;
        float nr;
    };

    std::vector<RingSpec> rings;
    rings.reserve(static_cast<std::size_t>(cap_rings * 2 + 2));

    // Bottom hemisphere (phi from 0 to pi/2)
    for (int i = 0; i <= cap_rings; ++i) {
        const float phi = (static_cast<float>(i) / static_cast<float>(cap_rings)) * (0.5f * kPi);
        const float sn = std::sin(phi);
        const float cs = std::cos(phi);
        rings.push_back(RingSpec{kBodyLow - kRadius * cs, kRadius * sn, -cs, sn});
    }
    // Top hemisphere (phi from pi/2 to pi)
    for (int i = 0; i <= cap_rings; ++i) {
        const float phi = 0.5f * kPi + (static_cast<float>(i) / static_cast<float>(cap_rings)) * (0.5f * kPi);
        const float sn = std::sin(phi);
        const float cs = std::cos(phi);
        rings.push_back(RingSpec{kBodyHigh - kRadius * cs, kRadius * sn, -cs, sn});
    }

    const int ring_count = static_cast<int>(rings.size());
    const int stride = slices + 1;
    for (int r = 0; r < ring_count; ++r) {
        const auto& spec = rings[static_cast<std::size_t>(r)];
        for (int s = 0; s <= slices; ++s) {
            const float theta = (static_cast<float>(s) / static_cast<float>(slices)) * kTwoPi;
            const float ct = std::cos(theta);
            const float st = std::sin(theta);
            const glm::vec3 pos{spec.r * ct, spec.y, spec.r * st};
            const glm::vec3 norm = glm::normalize(glm::vec3{spec.nr * ct, spec.ny, spec.nr * st});
            mb.vertices.push_back(MeshLibVertex{pos, norm});
        }
    }

    // Outward CCW winding verified for (theta -> +Z, ring -> +Y)
    for (int r = 0; r < ring_count - 1; ++r) {
        for (int s = 0; s < slices; ++s) {
            const auto i00 = static_cast<std::uint32_t>(r * stride + s);
            const auto i10 = static_cast<std::uint32_t>(r * stride + (s + 1));
            const auto i01 = static_cast<std::uint32_t>((r + 1) * stride + s);
            const auto i11 = static_cast<std::uint32_t>((r + 1) * stride + (s + 1));

            mb.indices.push_back(i00);
            mb.indices.push_back(i01);
            mb.indices.push_back(i11);

            mb.indices.push_back(i00);
            mb.indices.push_back(i11);
            mb.indices.push_back(i10);
        }
    }

    mb.end_submesh(desc);
}

constexpr int kMaxPrismSides = 16;

void fill_prism_ring(
    std::array<glm::vec3, kMaxPrismSides>& out_pts,
    int sides,
    float y,
    float radius) {
    // Anchor s=0 at 3pi/4 so sides=4 aligns cleanly with world +-X/+-Z axes
    constexpr float kStartAngle = 0.75f * kPi;
    const float r_scale = (sides == 4) ? (radius * 1.41421356f) : radius;
    for (int s = 0; s < sides; ++s) {
        const float theta = kStartAngle - (static_cast<float>(s) / static_cast<float>(sides)) * kTwoPi;
        out_pts[static_cast<std::size_t>(s)] = glm::vec3{r_scale * std::cos(theta), y, r_scale * std::sin(theta)};
    }
}

// Helper for N-sided tapered frustums with optional flat top/bottom caps (outward CCW)
void append_tapered_prism(
    MeshBuilder& mb,
    std::int32_t base_v,
    int sides,
    float y0,
    float y1,
    float r0,
    float r1,
    bool cap_bottom,
    bool cap_top) {
    std::array<glm::vec3, kMaxPrismSides> bot{};
    std::array<glm::vec3, kMaxPrismSides> top{};
    fill_prism_ring(bot, sides, y0, r0);
    fill_prism_ring(top, sides, y1, r1);

    for (int s = 0; s < sides; ++s) {
        const int next = (s + 1) % sides;
        mb.push_flat_quad(
            bot[static_cast<std::size_t>(s)],
            bot[static_cast<std::size_t>(next)],
            top[static_cast<std::size_t>(next)],
            top[static_cast<std::size_t>(s)],
            base_v);
    }

    if (cap_bottom) {
        for (int s = 1; s < sides - 1; ++s) {
            mb.push_flat_tri(
                bot[0],
                bot[static_cast<std::size_t>(s + 1)],
                bot[static_cast<std::size_t>(s)],
                base_v);
        }
    }
    if (cap_top) {
        for (int s = 1; s < sides - 1; ++s) {
            mb.push_flat_tri(
                top[0],
                top[static_cast<std::size_t>(s)],
                top[static_cast<std::size_t>(s + 1)],
                base_v);
        }
    }
}

void append_pyramid_cap(MeshBuilder& mb, std::int32_t base_v, int sides, float y_base, float y_apex, float radius) {
    std::array<glm::vec3, kMaxPrismSides> ring{};
    fill_prism_ring(ring, sides, y_base, radius);
    const glm::vec3 apex{0.0f, y_apex, 0.0f};
    for (int s = 0; s < sides; ++s) {
        const int next = (s + 1) % sides;
        mb.push_flat_tri(ring[static_cast<std::size_t>(s)], ring[static_cast<std::size_t>(next)], apex, base_v);
    }
}

// Mesh 1: Stepped Obelisk / Pillar (y in [0.0, 2.65])
void build_obelisk_lod(MeshBuilder& mb, SubMeshDesc& desc, int lod) {
    desc = mb.begin_submesh();
    if (lod == 0) {
        // LOD0 (84 tris): 12-sided plinth + chamfered collar + tapered shaft + apex
        append_tapered_prism(mb, desc.base_vertex, 12, 0.0f, 0.35f, 0.56f, 0.48f, false, false);
        append_tapered_prism(mb, desc.base_vertex, 12, 0.35f, 0.50f, 0.48f, 0.40f, false, false);
        append_tapered_prism(mb, desc.base_vertex, 12, 0.50f, 2.15f, 0.40f, 0.25f, false, false);
        append_pyramid_cap(mb, desc.base_vertex, 12, 2.15f, 2.65f, 0.25f);
    } else if (lod == 1) {
        // LOD1 (38 tris): 6-sided plinth + shaft + apex
        append_tapered_prism(mb, desc.base_vertex, 6, 0.0f, 0.35f, 0.56f, 0.48f, true, true);
        append_tapered_prism(mb, desc.base_vertex, 6, 0.35f, 2.15f, 0.40f, 0.25f, false, false);
        append_pyramid_cap(mb, desc.base_vertex, 6, 2.15f, 2.65f, 0.25f);
    } else {
        // LOD2 (12 tris): 4-sided ultra-low silhouette shaft + apex
        append_tapered_prism(mb, desc.base_vertex, 4, 0.0f, 2.15f, 0.44f, 0.25f, false, false);
        append_pyramid_cap(mb, desc.base_vertex, 4, 2.15f, 2.65f, 0.25f);
    }
    mb.end_submesh(desc);
}

// Mesh 2: Chamfered Crate / Monolith (y in [0.0, 1.80])
void build_monolith_lod(MeshBuilder& mb, SubMeshDesc& desc, int lod) {
    desc = mb.begin_submesh();
    if (lod <= 1) {
        const int sides = (lod == 0) ? 8 : 4;  // LOD0: 76 tris, LOD1: 36 tris
        append_tapered_prism(mb, desc.base_vertex, sides, 0.0f, 0.16f, 0.44f, 0.56f, true, false);
        append_tapered_prism(mb, desc.base_vertex, sides, 0.16f, 0.86f, 0.56f, 0.55f, false, false);
        append_tapered_prism(mb, desc.base_vertex, sides, 0.86f, 1.56f, 0.55f, 0.54f, false, false);
        append_tapered_prism(mb, desc.base_vertex, sides, 1.56f, 1.80f, 0.54f, 0.40f, false, true);
    } else {
        // LOD2 (12 tris): clean low-poly 4-sided crate box silhouette
        append_tapered_prism(mb, desc.base_vertex, 4, 0.0f, 1.80f, 0.54f, 0.48f, true, true);
    }
    mb.end_submesh(desc);
}

}  // namespace

MeshLibrary::~MeshLibrary() {
    destroy();
}

bool MeshLibrary::create() {
    if (!gl::CreateVertexArrays || !gl::CreateBuffers || !gl::NamedBufferStorage ||
        !gl::VertexArrayVertexBuffer || !gl::VertexArrayElementBuffer ||
        !gl::EnableVertexArrayAttrib || !gl::VertexArrayAttribFormat ||
        !gl::VertexArrayAttribBinding) {
        return false;
    }

    destroy();

    MeshBuilder mb;
    mb.vertices.reserve(2048);
    mb.indices.reserve(2560);

    // Family 0: Pawn / Capsule (252 -> 112 -> 36 triangles)
    build_capsule(mb, submeshes_[0], 14, 4);
    build_capsule(mb, submeshes_[1], 8, 3);
    build_capsule(mb, submeshes_[2], 6, 1);

    // Family 1: Obelisk / Pillar (84 -> 38 -> 12 triangles)
    build_obelisk_lod(mb, submeshes_[3], 0);
    build_obelisk_lod(mb, submeshes_[4], 1);
    build_obelisk_lod(mb, submeshes_[5], 2);

    // Family 2: Crate / Monolith (76 -> 36 -> 12 triangles)
    build_monolith_lod(mb, submeshes_[6], 0);
    build_monolith_lod(mb, submeshes_[7], 1);
    build_monolith_lod(mb, submeshes_[8], 2);

    gl::CreateVertexArrays(1, &vao_);
    gl::CreateBuffers(1, &vbo_);
    gl::CreateBuffers(1, &ebo_);

    const auto vbytes = static_cast<GLsizeiptr>(mb.vertices.size() * sizeof(MeshLibVertex));
    const auto ibytes = static_cast<GLsizeiptr>(mb.indices.size() * sizeof(std::uint32_t));
    gl::NamedBufferStorage(vbo_, vbytes, mb.vertices.data(), 0);
    gl::NamedBufferStorage(ebo_, ibytes, mb.indices.data(), 0);

    gl::VertexArrayVertexBuffer(vao_, 0, vbo_, 0, static_cast<GLsizei>(sizeof(MeshLibVertex)));
    gl::VertexArrayElementBuffer(vao_, ebo_);

    gl::EnableVertexArrayAttrib(vao_, 0);
    gl::VertexArrayAttribFormat(vao_, 0, 3, GL_FLOAT, GL_FALSE, static_cast<GLuint>(offsetof(MeshLibVertex, position)));
    gl::VertexArrayAttribBinding(vao_, 0, 0);

    gl::EnableVertexArrayAttrib(vao_, 1);
    gl::VertexArrayAttribFormat(vao_, 1, 3, GL_FLOAT, GL_FALSE, static_cast<GLuint>(offsetof(MeshLibVertex, normal)));
    gl::VertexArrayAttribBinding(vao_, 1, 0);

    vram_bytes_ = static_cast<std::size_t>(vbytes) + static_cast<std::size_t>(ibytes);
    total_indices_ = static_cast<std::uint32_t>(mb.indices.size());
    return true;
}

void MeshLibrary::destroy() noexcept {
    if (ebo_ && gl::DeleteBuffers) {
        gl::DeleteBuffers(1, &ebo_);
        ebo_ = 0;
    }
    if (vbo_ && gl::DeleteBuffers) {
        gl::DeleteBuffers(1, &vbo_);
        vbo_ = 0;
    }
    if (vao_ && gl::DeleteVertexArrays) {
        gl::DeleteVertexArrays(1, &vao_);
        vao_ = 0;
    }
    vram_bytes_ = 0;
    total_indices_ = 0;
    submeshes_ = {};
}

}  // namespace irige::rhi
