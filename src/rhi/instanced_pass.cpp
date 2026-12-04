#include "rhi/instanced_pass.hpp"

#include <algorithm>
#include <array>
#include <glm/gtc/type_ptr.hpp>

#include "rhi/gl_loader.hpp"
#include "rhi/shader_utils.hpp"

namespace irige::rhi {

InstancedPass::~InstancedPass() {
    shutdown();
}

bool InstancedPass::init(const std::string& vert_shader_path, const std::string& frag_shader_path) {
    if (!gl::CreateBuffers || !gl::NamedBufferStorage || !gl::NamedBufferSubData ||
        !gl::BindBuffer || !gl::BindBufferBase || !gl::MultiDrawElementsIndirect ||
        !gl::GetUniformLocation || !gl::ProgramUniformMatrix4fv ||
        !gl::ProgramUniform3fv || !gl::ProgramUniform1f) {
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

    const std::size_t ssbo_bytes = kMaxInstances * sizeof(IrigeInstanceData);
    const std::size_t indirect_bytes = kMeshBuckets * sizeof(DrawElementsIndirectCommand);

    gl::CreateBuffers(1, &ssbo_);
    gl::NamedBufferStorage(ssbo_, static_cast<GLsizeiptr>(ssbo_bytes), nullptr, GL_DYNAMIC_STORAGE_BIT);

    gl::CreateBuffers(1, &indirect_buf_);
    gl::NamedBufferStorage(indirect_buf_, static_cast<GLsizeiptr>(indirect_bytes), nullptr, GL_DYNAMIC_STORAGE_BIT);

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
}

std::size_t InstancedPass::upload_batch(
    const MeshLibrary& meshes,
    std::span<const IrigeInstanceData> visible_instances,
    std::span<const IrigeDrawBucket> buckets,
    std::span<DrawElementsIndirectCommand> cmd_scratch) noexcept {
    if (ssbo_ == 0 || indirect_buf_ == 0 || !meshes.is_valid() ||
        visible_instances.empty() || cmd_scratch.size() < kMeshBuckets) {
        return 0;
    }

    const std::size_t upload_count = std::min(visible_instances.size(), kMaxInstances);
    const std::size_t bucket_limit = std::min(buckets.size(), kMeshBuckets);

    std::size_t active_cmds = 0;
    for (std::size_t m = 0; m < bucket_limit; ++m) {
        const auto& bucket = buckets[m];
        const auto& sub = meshes.submesh(m);
        if (bucket.instance_count == 0 || sub.index_count == 0) {
            continue;
        }
        cmd_scratch[active_cmds++] = DrawElementsIndirectCommand{
            sub.index_count,
            bucket.instance_count,
            sub.first_index,
            sub.base_vertex,
            bucket.base_instance,
        };
    }

    if (active_cmds == 0) {
        return 0;
    }

    gl::NamedBufferSubData(
        ssbo_,
        0,
        static_cast<GLsizeiptr>(upload_count * sizeof(IrigeInstanceData)),
        visible_instances.data());
    gl::NamedBufferSubData(
        indirect_buf_,
        0,
        static_cast<GLsizeiptr>(active_cmds * sizeof(DrawElementsIndirectCommand)),
        cmd_scratch.data());

    return active_cmds;
}

void InstancedPass::dispatch_indirect(const MeshLibrary& meshes, std::size_t active_cmds) const noexcept {
    if (active_cmds == 0 || !meshes.is_valid() || ssbo_ == 0 || indirect_buf_ == 0) {
        return;
    }
    gl::BindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, ssbo_);
    gl::BindVertexArray(meshes.vao());
    gl::BindBuffer(GL_DRAW_INDIRECT_BUFFER, indirect_buf_);

    gl::MultiDrawElementsIndirect(
        GL_TRIANGLES,
        GL_UNSIGNED_INT,
        nullptr,
        static_cast<GLsizei>(active_cmds),
        0);

    gl::BindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
    gl::BindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
    gl::BindVertexArray(0);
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

    gl::UseProgram(program_);
    dispatch_indirect(meshes, active_cmds);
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
