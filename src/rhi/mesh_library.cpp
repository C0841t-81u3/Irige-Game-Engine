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
void build_capsule(MeshBuilder& mb, SubMeshDesc& desc) {
    desc = mb.begin_submesh();
    constexpr int kSlices = 14;
    constexpr int kCapRings = 4;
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
    rings.reserve(static_cast<std::size_t>(kCapRings * 2 + 2));

    // Bottom hemisphere (phi from 0 to pi/2)
    for (int i = 0; i <= kCapRings; ++i) {
        const float phi = (static_cast<float>(i) / static_cast<float>(kCapRings)) * (0.5f * kPi);
        const float sn = std::sin(phi);
        const float cs = std::cos(phi);
        rings.push_back(RingSpec{kBodyLow - kRadius * cs, kRadius * sn, -cs, sn});
    }
    // Top hemisphere (phi from pi/2 to pi)
    for (int i = 0; i <= kCapRings; ++i) {
        const float phi = 0.5f * kPi + (static_cast<float>(i) / static_cast<float>(kCapRings)) * (0.5f * kPi);
        const float sn = std::sin(phi);
        const float cs = std::cos(phi);
        rings.push_back(RingSpec{kBodyHigh - kRadius * cs, kRadius * sn, -cs, sn});
    }

    const int ring_count = static_cast<int>(rings.size());
    const int stride = kSlices + 1;
    for (int r = 0; r < ring_count; ++r) {
        const auto& spec = rings[static_cast<std::size_t>(r)];
        for (int s = 0; s <= kSlices; ++s) {
            const float theta = (static_cast<float>(s) / static_cast<float>(kSlices)) * kTwoPi;
            const float ct = std::cos(theta);
            const float st = std::sin(theta);
            const glm::vec3 pos{spec.r * ct, spec.y, spec.r * st};
            const glm::vec3 norm = glm::normalize(glm::vec3{spec.nr * ct, spec.ny, spec.nr * st});
            mb.vertices.push_back(MeshLibVertex{pos, norm});
        }
    }

    // Outward CCW winding verified for (theta -> +Z, ring -> +Y)
    for (int r = 0; r < ring_count - 1; ++r) {
        for (int s = 0; s < kSlices; ++s) {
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

// Helper for 4-sided tapered frustums with optional flat top/bottom caps
void append_tapered_box(
    MeshBuilder& mb,
    std::int32_t base_v,
    float y0,
    float y1,
    float half_w0,
    float half_w1,
    bool cap_bottom,
    bool cap_top) {
    const glm::vec3 b0{-half_w0, y0,  half_w0};
    const glm::vec3 b1{ half_w0, y0,  half_w0};
    const glm::vec3 b2{ half_w0, y0, -half_w0};
    const glm::vec3 b3{-half_w0, y0, -half_w0};

    const glm::vec3 t0{-half_w1, y1,  half_w1};
    const glm::vec3 t1{ half_w1, y1,  half_w1};
    const glm::vec3 t2{ half_w1, y1, -half_w1};
    const glm::vec3 t3{-half_w1, y1, -half_w1};

    mb.push_flat_quad(b0, b1, t1, t0, base_v);  // +Z front
    mb.push_flat_quad(b1, b2, t2, t1, base_v);  // +X right
    mb.push_flat_quad(b2, b3, t3, t2, base_v);  // -Z back
    mb.push_flat_quad(b3, b0, t0, t3, base_v);  // -X left

    if (cap_bottom) {
        mb.push_flat_quad(b3, b2, b1, b0, base_v);  // -Y bottom
    }
    if (cap_top) {
        mb.push_flat_quad(t0, t1, t2, t3, base_v);  // +Y top
    }
}

// Mesh 1: Stepped Obelisk / Pillar (y in [0.0, 2.65])
void build_obelisk(MeshBuilder& mb, SubMeshDesc& desc) {
    desc = mb.begin_submesh();
    // Base plinth
    append_tapered_box(mb, desc.base_vertex, 0.0f, 0.35f, 0.56f, 0.48f, true, true);
    // Tapered shaft
    append_tapered_box(mb, desc.base_vertex, 0.35f, 2.15f, 0.40f, 0.25f, false, false);

    // Pyramidion apex cap
    const glm::vec3 p0{-0.25f, 2.15f,  0.25f};
    const glm::vec3 p1{ 0.25f, 2.15f,  0.25f};
    const glm::vec3 p2{ 0.25f, 2.15f, -0.25f};
    const glm::vec3 p3{-0.25f, 2.15f, -0.25f};
    const glm::vec3 apex{0.0f, 2.65f, 0.0f};
    mb.push_flat_tri(p0, p1, apex, desc.base_vertex);
    mb.push_flat_tri(p1, p2, apex, desc.base_vertex);
    mb.push_flat_tri(p2, p3, apex, desc.base_vertex);
    mb.push_flat_tri(p3, p0, apex, desc.base_vertex);

    mb.end_submesh(desc);
}

// Mesh 2: Chamfered Crate / Monolith (y in [0.0, 1.80])
void build_monolith(MeshBuilder& mb, SubMeshDesc& desc) {
    desc = mb.begin_submesh();
    // Lower chamfer
    append_tapered_box(mb, desc.base_vertex, 0.0f, 0.16f, 0.44f, 0.56f, true, false);
    // Main armored block
    append_tapered_box(mb, desc.base_vertex, 0.16f, 1.56f, 0.56f, 0.54f, false, false);
    // Upper bevel crown
    append_tapered_box(mb, desc.base_vertex, 1.56f, 1.80f, 0.54f, 0.40f, false, true);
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
    mb.vertices.reserve(1024);
    mb.indices.reserve(2048);

    build_capsule(mb, submeshes_[0]);
    build_obelisk(mb, submeshes_[1]);
    build_monolith(mb, submeshes_[2]);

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
