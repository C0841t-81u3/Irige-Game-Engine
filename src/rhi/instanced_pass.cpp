#include "rhi/instanced_pass.hpp"

#include <algorithm>
#include <array>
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

}  // namespace

InstancedPass::~InstancedPass() {
    shutdown();
}

bool InstancedPass::init(const std::string& vert_shader_path, const std::string& frag_shader_path) {
    if (!gl::CreateBuffers || !gl::NamedBufferStorage || !gl::NamedBufferSubData ||
        !gl::BindBuffer || !gl::BindBufferBase || !gl::BindBufferRange ||
        !gl::MultiDrawElementsIndirect || !gl::GetUniformLocation ||
        !gl::ProgramUniformMatrix4fv || !gl::ProgramUniform3fv || !gl::ProgramUniform1f) {
        return false;
    }

    shutdown();

    program_ = build_gl_program_from_files(vert_shader_path, frag_shader_path);
    if (!program_) {
        return false;
    }

    u_view_proj_       = gl::GetUniformLocation(program_, "uViewProj");
    u_light_view_proj_ = gl::GetUniformLocation(program_, "uLightViewProj");
    u_shadow_map_      = gl::GetUniformLocation(program_, "uShadowMap");
    u_camera_pos_      = gl::GetUniformLocation(program_, "uCameraPos");
    u_sun_dir_         = gl::GetUniformLocation(program_, "uSunDir");
    u_sun_color_       = gl::GetUniformLocation(program_, "uSunColor");
    u_fog_density_     = gl::GetUniformLocation(program_, "uFogDensity");
    u_shadow_enabled_  = gl::GetUniformLocation(program_, "uShadowEnabled");
    u_shadow_bias_     = gl::GetUniformLocation(program_, "uShadowBias");

    GLint raw_align = 256;
    if (gl::GetIntegerv) {
        gl::GetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT, &raw_align);
    }
    ssbo_offset_align_ = std::max<std::size_t>(
        256u,
        (raw_align > 0) ? static_cast<std::size_t>(raw_align) : 256u);

    const std::size_t raw_frame_ssbo =
        kMaxFrameInstances * sizeof(IrigeInstanceData) +
        kMaxBatchesPerFrame * ssbo_offset_align_;
    ssbo_frame_stride_ = align_up(raw_frame_ssbo, ssbo_offset_align_);
    const std::size_t ssbo_bytes = ssbo_frame_stride_ * kRingFrames;

    const std::size_t raw_frame_indirect =
        kMaxFrameCommands * sizeof(DrawElementsIndirectCommand) +
        kMaxBatchesPerFrame * 16u;
    indirect_frame_stride_ = align_up(raw_frame_indirect, 16u);
    const std::size_t indirect_bytes = indirect_frame_stride_ * kRingFrames;

    gl::CreateBuffers(1, &ssbo_);
    gl::NamedBufferStorage(ssbo_, static_cast<GLsizeiptr>(ssbo_bytes), nullptr, GL_DYNAMIC_STORAGE_BIT);

    gl::CreateBuffers(1, &indirect_buf_);
    gl::NamedBufferStorage(indirect_buf_, static_cast<GLsizeiptr>(indirect_bytes), nullptr, GL_DYNAMIC_STORAGE_BIT);

    ring_frame_ = 0u;
    ssbo_cursor_ = 0u;
    ssbo_frame_end_ = ssbo_frame_stride_;
    indirect_cursor_ = 0u;
    indirect_frame_end_ = indirect_frame_stride_;
    active_ssbo_offset_ = 0u;
    active_ssbo_size_ = 0u;
    active_indirect_offset_ = 0u;

    vram_bytes_ = ssbo_bytes + indirect_bytes;
    return true;
}

void InstancedPass::shutdown() noexcept {
    if (indirect_buf_ && gl::DeleteBuffers) {
        gl::DeleteBuffers(1, &indirect_buf_);
        indirect_buf_ = 0;
    }
    if (ssbo_ && gl::DeleteBuffers) {
        gl::DeleteBuffers(1, &ssbo_);
        ssbo_ = 0;
    }
    if (program_ && gl::DeleteProgram) {
        gl::DeleteProgram(program_);
        program_ = 0;
    }
    vram_bytes_ = 0;
    ssbo_frame_stride_ = 0;
    indirect_frame_stride_ = 0;
    ring_frame_ = 0;
    ssbo_cursor_ = 0;
    ssbo_frame_end_ = 0;
    indirect_cursor_ = 0;
    indirect_frame_end_ = 0;
    active_ssbo_offset_ = 0;
    active_ssbo_size_ = 0;
    active_indirect_offset_ = 0;
}

void InstancedPass::begin_frame() noexcept {
    if (!is_valid()) {
        return;
    }
    ring_frame_ = (ring_frame_ + 1u) % kRingFrames;
    ssbo_cursor_ = ring_frame_ * ssbo_frame_stride_;
    ssbo_frame_end_ = ssbo_cursor_ + ssbo_frame_stride_;
    indirect_cursor_ = ring_frame_ * indirect_frame_stride_;
    indirect_frame_end_ = indirect_cursor_ + indirect_frame_stride_;
    active_ssbo_offset_ = ssbo_cursor_;
    active_ssbo_size_ = 0u;
    active_indirect_offset_ = indirect_cursor_;
}

std::size_t InstancedPass::upload_batch(
    const MeshLibrary& meshes,
    std::span<const IrigeInstanceData> visible_instances,
    std::span<const IrigeDrawBucket> buckets,
    std::span<DrawElementsIndirectCommand> cmd_scratch) noexcept {
    if (ssbo_ == 0 || indirect_buf_ == 0 || !meshes.is_valid() ||
        visible_instances.empty() || buckets.empty()) {
        return 0;
    }

    const bool multi_lod = buckets.size() >= kTotalBuckets;
    const std::size_t bucket_limit = multi_lod ? kTotalBuckets : std::min(buckets.size(), kMeshBuckets);
    if (cmd_scratch.size() < bucket_limit) {
        return 0;
    }

    const std::size_t upload_count = std::min(visible_instances.size(), kMaxInstances);
    std::size_t active_cmds = 0;
    for (std::size_t m = 0; m < bucket_limit; ++m) {
        const auto& bucket = buckets[m];
        const auto& sub = multi_lod ? meshes.submesh_slot(m) : meshes.submesh(m, 0u);
        if (bucket.instance_count == 0 || sub.index_count == 0 || bucket.base_instance >= upload_count) {
            continue;
        }
        const std::uint32_t clamped_count = static_cast<std::uint32_t>(
            std::min<std::size_t>(bucket.instance_count, upload_count - bucket.base_instance));
        cmd_scratch[active_cmds++] = DrawElementsIndirectCommand{
            sub.index_count,
            clamped_count,
            sub.first_index,
            sub.base_vertex,
            bucket.base_instance,
        };
    }

    if (active_cmds == 0) {
        return 0;
    }

    const std::size_t upload_bytes = upload_count * sizeof(IrigeInstanceData);
    const std::size_t cmd_bytes = active_cmds * sizeof(DrawElementsIndirectCommand);

    std::size_t next_ssbo = align_up(ssbo_cursor_, ssbo_offset_align_);
    std::size_t next_indirect = align_up(indirect_cursor_, 16u);
    if (next_ssbo + upload_bytes > ssbo_frame_end_ ||
        next_indirect + cmd_bytes > indirect_frame_end_) {
        begin_frame();
        next_ssbo = align_up(ssbo_cursor_, ssbo_offset_align_);
        next_indirect = align_up(indirect_cursor_, 16u);
    }

    gl::NamedBufferSubData(
        ssbo_,
        static_cast<GLintptr>(next_ssbo),
        static_cast<GLsizeiptr>(upload_bytes),
        visible_instances.data());
    gl::NamedBufferSubData(
        indirect_buf_,
        static_cast<GLintptr>(next_indirect),
        static_cast<GLsizeiptr>(cmd_bytes),
        cmd_scratch.data());

    active_ssbo_offset_ = next_ssbo;
    active_ssbo_size_ = upload_bytes;
    active_indirect_offset_ = next_indirect;

    ssbo_cursor_ = next_ssbo + upload_bytes;
    indirect_cursor_ = next_indirect + cmd_bytes;

    return active_cmds;
}

void InstancedPass::dispatch_external_indirect(
    const MeshLibrary& meshes,
    std::uint32_t ssbo_buf,
    std::size_t ssbo_offset,
    std::size_t ssbo_size,
    std::uint32_t indirect_buf,
    std::size_t indirect_offset,
    std::size_t cmd_count) const noexcept {
    if (cmd_count == 0 || !meshes.is_valid() || ssbo_buf == 0 || indirect_buf == 0 || ssbo_size == 0u) {
        return;
    }
    gl::BindBufferRange(
        GL_SHADER_STORAGE_BUFFER,
        0,
        ssbo_buf,
        static_cast<GLintptr>(ssbo_offset),
        static_cast<GLsizeiptr>(ssbo_size));
    gl::BindVertexArray(meshes.vao());
    gl::BindBuffer(GL_DRAW_INDIRECT_BUFFER, indirect_buf);

    gl::MultiDrawElementsIndirect(
        GL_TRIANGLES,
        GL_UNSIGNED_INT,
        reinterpret_cast<const void*>(static_cast<std::uintptr_t>(indirect_offset)),
        static_cast<GLsizei>(cmd_count),
        0);

    gl::BindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
    gl::BindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
    gl::BindVertexArray(0);
}

void InstancedPass::dispatch_indirect(const MeshLibrary& meshes, std::size_t active_cmds) const noexcept {
    dispatch_external_indirect(
        meshes,
        ssbo_,
        active_ssbo_offset_,
        active_ssbo_size_,
        indirect_buf_,
        active_indirect_offset_,
        active_cmds);
}

void InstancedPass::bind_frame_uniforms(const FrameUniforms& frame) const noexcept {
    gl::ProgramUniformMatrix4fv(program_, u_view_proj_, 1, GL_FALSE, glm::value_ptr(frame.view_proj));
    if (u_light_view_proj_ >= 0) {
        gl::ProgramUniformMatrix4fv(program_, u_light_view_proj_, 1, GL_FALSE, glm::value_ptr(frame.light_view_proj));
    }
    if (u_shadow_map_ >= 0 && gl::ProgramUniform1i) {
        gl::ProgramUniform1i(program_, u_shadow_map_, 3);
    }
    if (frame.shadow_map_texture != 0 && gl::BindTextureUnit) {
        gl::BindTextureUnit(3, frame.shadow_map_texture);
    }
    if (u_shadow_enabled_ >= 0) {
        const float enabled = (frame.shadow_map_texture != 0 && frame.shadow_enabled > 0.5f) ? 1.0f : 0.0f;
        gl::ProgramUniform1f(program_, u_shadow_enabled_, enabled);
    }
    if (u_shadow_bias_ >= 0) {
        gl::ProgramUniform1f(program_, u_shadow_bias_, frame.shadow_bias);
    }
    gl::ProgramUniform3fv(program_, u_camera_pos_, 1, glm::value_ptr(frame.camera_pos));
    gl::ProgramUniform3fv(program_, u_sun_dir_, 1, glm::value_ptr(frame.sun_dir));
    gl::ProgramUniform3fv(program_, u_sun_color_, 1, glm::value_ptr(frame.sun_color));
    gl::ProgramUniform1f(program_, u_fog_density_, frame.fog_density);
}

std::uint32_t InstancedPass::render(
    const FrameUniforms& frame,
    const MeshLibrary& meshes,
    std::span<const IrigeInstanceData> visible_instances,
    std::span<const IrigeDrawBucket> buckets,
    std::span<DrawElementsIndirectCommand> cmd_scratch) noexcept {
    if (!is_valid()) {
        return 0;
    }
    const std::size_t active_cmds = upload_batch(meshes, visible_instances, buckets, cmd_scratch);
    if (active_cmds == 0) {
        return 0;
    }

    bind_frame_uniforms(frame);
    gl::UseProgram(program_);
    dispatch_indirect(meshes, active_cmds);
    gl::UseProgram(0);
    return 1u;
}

std::uint32_t InstancedPass::render_external_indirect(
    const FrameUniforms& frame,
    const MeshLibrary& meshes,
    std::uint32_t ssbo_buf,
    std::size_t ssbo_offset,
    std::size_t ssbo_size,
    std::uint32_t indirect_buf,
    std::size_t indirect_offset,
    std::size_t cmd_count) noexcept {
    if (!is_valid() || cmd_count == 0u || ssbo_buf == 0u || indirect_buf == 0u || ssbo_size == 0u) {
        return 0u;
    }
    bind_frame_uniforms(frame);
    gl::UseProgram(program_);
    dispatch_external_indirect(
        meshes,
        ssbo_buf,
        ssbo_offset,
        ssbo_size,
        indirect_buf,
        indirect_offset,
        cmd_count);
    gl::UseProgram(0);
    return 1u;
}

std::uint32_t InstancedPass::render_submesh(
    const FrameUniforms& frame,
    const MeshLibrary& meshes,
    std::uint32_t submesh_idx,
    std::span<const IrigeInstanceData> instances,
    std::span<DrawElementsIndirectCommand> cmd_scratch) noexcept {
    if (instances.empty() || submesh_idx >= kMeshBuckets) {
        return 0u;
    }
    std::array<IrigeDrawBucket, kMeshBuckets> buckets{};
    const std::uint32_t clamped = static_cast<std::uint32_t>(std::min(instances.size(), kMaxInstances));
    buckets[submesh_idx] = IrigeDrawBucket{0u, clamped};
    return render(frame, meshes, instances.subspan(0u, clamped), buckets, cmd_scratch);
}

}  // namespace irige::rhi
