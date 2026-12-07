#include "rhi/gpu_cull_pass.hpp"

#include <algorithm>
#include <numeric>
#include <glm/gtc/type_ptr.hpp>

#include "rhi/gl_loader.hpp"
#include "rhi/shader_utils.hpp"

namespace irige::rhi {

namespace {

[[nodiscard]] constexpr std::size_t align_up(std::size_t value, std::size_t alignment) noexcept {
    if (alignment <= 1u) {
        return value;
    }
    const std::size_t rem = value % alignment;
    return (rem == 0u) ? value : (value + (alignment - rem));
}

constexpr std::size_t kBucketStateBytes = 32u * sizeof(std::uint32_t);
constexpr std::size_t kIndirectSlotBytes = GpuCullPass::kBuckets * sizeof(DrawElementsIndirectCommand);

}  // namespace

LodDistances lod_distances_for_preset(
    QualityPreset preset,
    float base_lod1,
    float base_lod2) noexcept {
    constexpr std::array<float, 4> kPresetScale = {0.55f, 0.85f, 1.0f, 1.35f};
    const auto idx = static_cast<std::size_t>(preset);
    const float scale = (idx < kPresetScale.size()) ? kPresetScale[idx] : 1.0f;

    const float safe_base1 = std::max(10.0f, base_lod1);
    const float safe_base2 = std::max(safe_base1 + 8.0f, base_lod2);
    const float lod1 = std::max(10.0f, safe_base1 * scale);
    const float lod2 = std::max(lod1 + 8.0f, safe_base2 * scale);
    return LodDistances{lod1, lod2};
}

GpuCullPass::~GpuCullPass() {
    shutdown();
}

bool GpuCullPass::init(
    const std::string& count_comp_path,
    const std::string& prefix_comp_path,
    const std::string& scatter_comp_path) {
    if (!gl::CreateBuffers || !gl::NamedBufferStorage || !gl::NamedBufferSubData ||
        !gl::BindBufferRange || !gl::BindBufferBase || !gl::DispatchCompute ||
        !gl::MemoryBarrier || !gl::GetUniformLocation || !gl::ProgramUniform1ui ||
        !gl::ProgramUniform1f || !gl::ProgramUniform4fv) {
        return false;
    }

    shutdown();

    count_prog_ = build_compute_program_from_file(count_comp_path);
    prefix_prog_ = build_compute_program_from_file(prefix_comp_path);
    scatter_prog_ = build_compute_program_from_file(scatter_comp_path);
    if (!count_prog_ || !prefix_prog_ || !scatter_prog_) {
        shutdown();
        return false;
    }

    u_count_entity_count_ = gl::GetUniformLocation(count_prog_, "uEntityCount");
    u_count_enable_cull_ = gl::GetUniformLocation(count_prog_, "uEnableCull");
    u_count_camera_pos_ = gl::GetUniformLocation(count_prog_, "uCameraPos");
    u_count_lod1_dist_ = gl::GetUniformLocation(count_prog_, "uLod1Dist");
    u_count_lod2_dist_ = gl::GetUniformLocation(count_prog_, "uLod2Dist");
    u_count_frustum_planes_ = gl::GetUniformLocation(count_prog_, "uFrustumPlanes");
    u_scatter_entity_count_ = gl::GetUniformLocation(scatter_prog_, "uEntityCount");
    u_scatter_max_output_ = gl::GetUniformLocation(scatter_prog_, "uMaxOutput");

    GLint raw_align = 256;
    if (gl::GetIntegerv) {
        gl::GetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT, &raw_align);
    }
    ssbo_align_ = std::max<std::size_t>(256u, (raw_align > 0) ? static_cast<std::size_t>(raw_align) : 256u);

    raw_frame_stride_ = align_up(kMaxEntities * sizeof(IrigeGpuRawInstance), ssbo_align_);
    vis_slot_stride_ = align_up(kMaxEntities * sizeof(std::uint32_t), ssbo_align_);
    bucket_slot_stride_ = align_up(kBucketStateBytes, ssbo_align_);
    out_slot_stride_ = align_up(kMaxEntities * sizeof(IrigeInstanceData), ssbo_align_);
    indirect_slot_stride_ = align_up(kIndirectSlotBytes, 256u);

    const std::size_t raw_bytes = raw_frame_stride_ * kUploadRingFrames;
    const std::size_t vis_bytes = vis_slot_stride_ * kDispatchRingSlots;
    const std::size_t bucket_bytes = bucket_slot_stride_ * kDispatchRingSlots;
    const std::size_t meta_bytes = kBuckets * sizeof(GpuSubMeshMeta);
    const std::size_t out_bytes = out_slot_stride_ * kDispatchRingSlots;
    const std::size_t indirect_bytes = indirect_slot_stride_ * kDispatchRingSlots;

    gl::CreateBuffers(1, &raw_ssbo_);
    gl::NamedBufferStorage(raw_ssbo_, static_cast<GLsizeiptr>(raw_bytes), nullptr, GL_DYNAMIC_STORAGE_BIT);

    gl::CreateBuffers(1, &vis_ssbo_);
    gl::NamedBufferStorage(vis_ssbo_, static_cast<GLsizeiptr>(vis_bytes), nullptr, GL_DYNAMIC_STORAGE_BIT);

    gl::CreateBuffers(1, &bucket_state_ssbo_);
    gl::NamedBufferStorage(bucket_state_ssbo_, static_cast<GLsizeiptr>(bucket_bytes), nullptr, GL_DYNAMIC_STORAGE_BIT);

    gl::CreateBuffers(1, &submesh_meta_ssbo_);
    gl::NamedBufferStorage(submesh_meta_ssbo_, static_cast<GLsizeiptr>(meta_bytes), nullptr, GL_DYNAMIC_STORAGE_BIT);

    gl::CreateBuffers(1, &out_ssbo_);
    gl::NamedBufferStorage(out_ssbo_, static_cast<GLsizeiptr>(out_bytes), nullptr, GL_DYNAMIC_STORAGE_BIT);

    gl::CreateBuffers(1, &indirect_buf_);
    gl::NamedBufferStorage(indirect_buf_, static_cast<GLsizeiptr>(indirect_bytes), nullptr, GL_DYNAMIC_STORAGE_BIT);

    vram_bytes_ = raw_bytes + vis_bytes + bucket_bytes + meta_bytes + out_bytes + indirect_bytes;
    reset_stats();
    return true;
}

void GpuCullPass::shutdown() noexcept {
    for (std::size_t i = 0; i < kDispatchRingSlots; ++i) {
        delete_slot_fence(i);
    }

    auto delete_buf = [](std::uint32_t& id) noexcept {
        if (id && gl::DeleteBuffers) {
            gl::DeleteBuffers(1, &id);
            id = 0;
        }
    };
    delete_buf(indirect_buf_);
    delete_buf(out_ssbo_);
    delete_buf(submesh_meta_ssbo_);
    delete_buf(bucket_state_ssbo_);
    delete_buf(vis_ssbo_);
    delete_buf(raw_ssbo_);

    auto delete_prog = [](std::uint32_t& id) noexcept {
        if (id && gl::DeleteProgram) {
            gl::DeleteProgram(id);
            id = 0;
        }
    };
    delete_prog(scatter_prog_);
    delete_prog(prefix_prog_);
    delete_prog(count_prog_);

    vram_bytes_ = 0;
    upload_frame_ = 0;
    dispatch_slot_ = 0;
    last_dispatched_slot_ = 0;
    uploaded_raw_count_ = 0;
    uploaded_mesh_vao_ = 0;
    reset_stats();
}

void GpuCullPass::reset_stats() noexcept {
    last_color_bucket_counts_.fill(0u);
    last_color_visible_ = 0u;
    has_color_visible_ = false;
}

void GpuCullPass::delete_slot_fence(std::size_t slot_idx) noexcept {
    void* raw_fence = slots_[slot_idx].fence;
    if (raw_fence && gl::DeleteSync) {
        gl::DeleteSync(static_cast<GLsync>(raw_fence));
    }
    slots_[slot_idx].fence = nullptr;
    slots_[slot_idx].is_color_pass = false;
    slots_[slot_idx].entity_count = 0u;
}

void GpuCullPass::poll_completed_slot(std::size_t slot_idx, bool block_if_busy) noexcept {
    DispatchSlotState& slot = slots_[slot_idx];
    if (!slot.fence || !gl::ClientWaitSync) {
        return;
    }

    auto sync = static_cast<GLsync>(slot.fence);
    const GLuint64 timeout_ns = block_if_busy ? 50'000'000ULL : 0ULL;
    const GLenum res = gl::ClientWaitSync(sync, GL_SYNC_FLUSH_COMMANDS_BIT, timeout_ns);
    if (res != GL_ALREADY_SIGNALED && res != GL_CONDITION_SATISFIED) {
        return;
    }

    if (slot.is_color_pass && gl::GetNamedBufferSubData) {
        std::array<std::uint32_t, kBuckets> counts{};
        const auto offset = static_cast<GLintptr>(slot_idx * bucket_slot_stride_);
        gl::GetNamedBufferSubData(
            bucket_state_ssbo_,
            offset,
            static_cast<GLsizeiptr>(counts.size() * sizeof(std::uint32_t)),
            counts.data());
        last_color_bucket_counts_ = counts;
        last_color_visible_ = std::accumulate(counts.begin(), counts.end(), std::uint32_t{0});
        has_color_visible_ = true;
    }

    delete_slot_fence(slot_idx);
}

void GpuCullPass::begin_frame() noexcept {
    if (!is_valid()) {
        return;
    }
    upload_frame_ = (upload_frame_ + 1u) % kUploadRingFrames;
    uploaded_raw_count_ = 0u;
    for (std::size_t i = 0; i < kDispatchRingSlots; ++i) {
        poll_completed_slot(i, false);
    }
}

void GpuCullPass::upload_submesh_meta(const MeshLibrary& meshes) noexcept {
    if (!meshes.is_valid() || uploaded_mesh_vao_ == meshes.vao()) {
        return;
    }
    std::array<GpuSubMeshMeta, kBuckets> meta{};
    for (std::size_t slot = 0; slot < kBuckets; ++slot) {
        const SubMeshDesc& sub = meshes.submesh_slot(slot);
        meta[slot] = GpuSubMeshMeta{sub.index_count, sub.first_index, sub.base_vertex, 0u};
    }
    gl::NamedBufferSubData(
        submesh_meta_ssbo_,
        0,
        static_cast<GLsizeiptr>(meta.size() * sizeof(GpuSubMeshMeta)),
        meta.data());
    uploaded_mesh_vao_ = meshes.vao();
}

void GpuCullPass::upload_raw_instances(
    const MeshLibrary& meshes,
    std::span<const IrigeGpuRawInstance> raw_instances) noexcept {
    if (!is_valid() || !meshes.is_valid() || raw_instances.empty()) {
        uploaded_raw_count_ = 0u;
        return;
    }

    upload_submesh_meta(meshes);
    const std::size_t clamped = std::min(raw_instances.size(), kMaxEntities);
    const auto offset = static_cast<GLintptr>(upload_frame_ * raw_frame_stride_);
    const auto bytes = static_cast<GLsizeiptr>(clamped * sizeof(IrigeGpuRawInstance));

    gl::NamedBufferSubData(raw_ssbo_, offset, bytes, raw_instances.data());
    gl::MemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);
    uploaded_raw_count_ = static_cast<std::uint32_t>(clamped);
}

GpuCullDispatch GpuCullPass::dispatch(
    const MeshLibrary& meshes,
    std::uint32_t raw_count,
    const float* frustum_planes24,
    bool enable_culling,
    const glm::vec3& camera_pos,
    float lod1_distance,
    float lod2_distance,
    bool record_color_stats) noexcept {
    GpuCullDispatch result{};
    const std::uint32_t count = std::min(raw_count, uploaded_raw_count_);
    if (!is_valid() || !meshes.is_valid() || count == 0u) {
        return result;
    }

    const std::size_t slot = dispatch_slot_;
    dispatch_slot_ = (dispatch_slot_ + 1u) % kDispatchRingSlots;
    poll_completed_slot(slot, true);
    delete_slot_fence(slot);

    const std::size_t raw_offset = upload_frame_ * raw_frame_stride_;
    const std::size_t vis_offset = slot * vis_slot_stride_;
    const std::size_t bucket_offset = slot * bucket_slot_stride_;
    const std::size_t out_offset = slot * out_slot_stride_;
    const std::size_t indirect_offset = slot * indirect_slot_stride_;

    constexpr std::array<std::uint32_t, kBuckets> kZeroCounts{};
    gl::NamedBufferSubData(
        bucket_state_ssbo_,
        static_cast<GLintptr>(bucket_offset),
        static_cast<GLsizeiptr>(kZeroCounts.size() * sizeof(std::uint32_t)),
        kZeroCounts.data());
    gl::MemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);

    const float safe_lod1 = std::max(1.0f, lod1_distance);
    const float safe_lod2 = std::max(safe_lod1, lod2_distance);
    const bool cull_flag = enable_culling && frustum_planes24 != nullptr;
    constexpr std::array<float, 24> kIdentityPlanes{};
    const float* plane_ptr = frustum_planes24 ? frustum_planes24 : kIdentityPlanes.data();
    const glm::vec4 cam_vec{camera_pos, 1.0f};

    gl::BindBufferRange(GL_SHADER_STORAGE_BUFFER, 0, raw_ssbo_,
        static_cast<GLintptr>(raw_offset),
        static_cast<GLsizeiptr>(count * sizeof(IrigeGpuRawInstance)));
    gl::BindBufferRange(GL_SHADER_STORAGE_BUFFER, 1, vis_ssbo_,
        static_cast<GLintptr>(vis_offset),
        static_cast<GLsizeiptr>(count * sizeof(std::uint32_t)));
    gl::BindBufferRange(GL_SHADER_STORAGE_BUFFER, 2, bucket_state_ssbo_,
        static_cast<GLintptr>(bucket_offset),
        static_cast<GLsizeiptr>(kBucketStateBytes));
    gl::BindBufferRange(GL_SHADER_STORAGE_BUFFER, 3, submesh_meta_ssbo_,
        0,
        static_cast<GLsizeiptr>(kBuckets * sizeof(GpuSubMeshMeta)));
    gl::BindBufferRange(GL_SHADER_STORAGE_BUFFER, 4, indirect_buf_,
        static_cast<GLintptr>(indirect_offset),
        static_cast<GLsizeiptr>(kIndirectSlotBytes));
    gl::BindBufferRange(GL_SHADER_STORAGE_BUFFER, 5, out_ssbo_,
        static_cast<GLintptr>(out_offset),
        static_cast<GLsizeiptr>(count * sizeof(IrigeInstanceData)));

    // Pass 1: Frustum Cull + LOD Selection + Bucket Histogram
    gl::ProgramUniform1ui(count_prog_, u_count_entity_count_, count);
    gl::ProgramUniform1ui(count_prog_, u_count_enable_cull_, cull_flag ? 1u : 0u);
    gl::ProgramUniform4fv(count_prog_, u_count_camera_pos_, 1, glm::value_ptr(cam_vec));
    gl::ProgramUniform1f(count_prog_, u_count_lod1_dist_, safe_lod1);
    gl::ProgramUniform1f(count_prog_, u_count_lod2_dist_, safe_lod2);
    gl::ProgramUniform4fv(count_prog_, u_count_frustum_planes_, 6, plane_ptr);
    gl::UseProgram(count_prog_);
    const auto groups = static_cast<GLuint>((count + kWorkgroupSize - 1u) / kWorkgroupSize);
    gl::DispatchCompute(groups, 1u, 1u);
    gl::MemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

    // Pass 2: Exclusive Prefix Sum & Direct GPU Indirect Command Writing (1 workgroup)
    gl::UseProgram(prefix_prog_);
    gl::DispatchCompute(1u, 1u, 1u);
    gl::MemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

    // Pass 3: Lockless Matrix Construction & Compacted SSBO Scatter
    gl::ProgramUniform1ui(scatter_prog_, u_scatter_entity_count_, count);
    gl::ProgramUniform1ui(scatter_prog_, u_scatter_max_output_, count);
    gl::UseProgram(scatter_prog_);
    gl::DispatchCompute(groups, 1u, 1u);
    gl::MemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_COMMAND_BARRIER_BIT);

    gl::UseProgram(0);
    for (GLuint b = 0; b <= 5; ++b) {
        gl::BindBufferBase(GL_SHADER_STORAGE_BUFFER, b, 0);
    }

    if (gl::FenceSync) {
        GLsync fence = gl::FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        slots_[slot] = DispatchSlotState{fence, record_color_stats, count};
        if (fence && gl::ClientWaitSync) {
            // 0ns timeout flushes command buffer without blocking CPU/GPU synchronization
            (void)gl::ClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, 0ULL);
        }
    }
    last_dispatched_slot_ = slot;

    result.out_ssbo = out_ssbo_;
    result.out_offset = out_offset;
    result.out_size = static_cast<std::size_t>(count) * sizeof(IrigeInstanceData);
    result.indirect_buf = indirect_buf_;
    result.indirect_offset = indirect_offset;
    result.entity_count = count;
    result.valid = true;
    return result;
}

std::uint32_t GpuCullPass::poll_visible_entities(std::uint32_t max_entities) noexcept {
    for (std::size_t i = 0; i < kDispatchRingSlots; ++i) {
        poll_completed_slot(i, false);
    }
    if (!has_color_visible_) {
        return max_entities;
    }
    return std::min(last_color_visible_, max_entities);
}

bool GpuCullPass::readback_last_dispatch(
    std::span<DrawElementsIndirectCommand, kBuckets> out_cmds,
    std::span<IrigeInstanceData> out_instances,
    std::array<std::uint32_t, kBuckets>* out_bucket_counts) const noexcept {
    if (!is_valid() || !gl::GetNamedBufferSubData) {
        return false;
    }
    const std::size_t slot = last_dispatched_slot_;
    if (slots_[slot].fence && gl::ClientWaitSync) {
        gl::ClientWaitSync(static_cast<GLsync>(slots_[slot].fence), GL_SYNC_FLUSH_COMMANDS_BIT, 2'000'000'000ULL);
    }
    gl::MemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_COMMAND_BARRIER_BIT);

    gl::GetNamedBufferSubData(
        indirect_buf_,
        static_cast<GLintptr>(slot * indirect_slot_stride_),
        static_cast<GLsizeiptr>(kIndirectSlotBytes),
        out_cmds.data());

    if (out_bucket_counts) {
        gl::GetNamedBufferSubData(
            bucket_state_ssbo_,
            static_cast<GLintptr>(slot * bucket_slot_stride_),
            static_cast<GLsizeiptr>(kBuckets * sizeof(std::uint32_t)),
            out_bucket_counts->data());
    }

    if (!out_instances.empty()) {
        const std::size_t copy_count = std::min(out_instances.size(), static_cast<std::size_t>(slots_[slot].entity_count));
        if (copy_count > 0u) {
            gl::GetNamedBufferSubData(
                out_ssbo_,
                static_cast<GLintptr>(slot * out_slot_stride_),
                static_cast<GLsizeiptr>(copy_count * sizeof(IrigeInstanceData)),
                out_instances.data());
        }
    }
    return true;
}

}  // namespace irige::rhi
