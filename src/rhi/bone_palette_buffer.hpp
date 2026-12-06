#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <glm/glm.hpp>

#include "assets/skeleton.hpp"
#include "rhi/gl_loader.hpp"

namespace irige::rhi {

/// Triple-buffered OpenGL 4.5 ring SSBO storing skeletal bone matrix palettes at binding 1.
/// Each draw uploads into an offset-aligned ring slot so shadow and color passes never stall.
class BonePaletteBuffer {
public:
    static constexpr std::size_t kRingFrames = 3u;
    static constexpr std::size_t kMaxSlotsPerFrame = 32u;
    static constexpr std::size_t kRawSlotBytes = assets::kMaxBones * sizeof(glm::mat4);

    BonePaletteBuffer() noexcept = default;
    ~BonePaletteBuffer() { shutdown(); }

    BonePaletteBuffer(const BonePaletteBuffer&) = delete;
    BonePaletteBuffer& operator=(const BonePaletteBuffer&) = delete;

    bool init() noexcept {
        if (!gl::CreateBuffers || !gl::NamedBufferStorage || !gl::NamedBufferSubData || !gl::BindBufferRange) {
            return false;
        }
        shutdown();

        GLint align_raw = 256;
        if (gl::GetIntegerv) {
            gl::GetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT, &align_raw);
        }
        offset_align_ = std::max<std::size_t>(static_cast<std::size_t>(align_raw), 256u);
        slot_stride_ = ((kRawSlotBytes + offset_align_ - 1u) / offset_align_) * offset_align_;
        frame_stride_ = kMaxSlotsPerFrame * slot_stride_;
        total_bytes_ = kRingFrames * frame_stride_;

        gl::CreateBuffers(1, &ssbo_);
        gl::NamedBufferStorage(ssbo_, static_cast<GLsizeiptr>(total_bytes_), nullptr, GL_DYNAMIC_STORAGE_BIT);

        ring_frame_ = 0u;
        slot_cursor_ = 0u;
        return ssbo_ != 0u;
    }

    void shutdown() noexcept {
        if (ssbo_ && gl::DeleteBuffers) {
            gl::DeleteBuffers(1, &ssbo_);
            ssbo_ = 0u;
        }
        slot_stride_ = 0u;
        frame_stride_ = 0u;
        total_bytes_ = 0u;
        ring_frame_ = 0u;
        slot_cursor_ = 0u;
    }

    void begin_frame() noexcept {
        ring_frame_ = (ring_frame_ + 1u) % kRingFrames;
        slot_cursor_ = 0u;
    }

    /// Uploads `bones` (or a single identity matrix fallback when empty) and binds SSBO binding 1.
    bool upload_and_bind(std::span<const glm::mat4> bones) noexcept {
        if (!is_valid()) {
            return false;
        }
        if (slot_cursor_ >= kMaxSlotsPerFrame) {
            begin_frame();
        }

        const std::size_t frame_base = ring_frame_ * frame_stride_;
        const std::size_t byte_offset = frame_base + slot_cursor_ * slot_stride_;
        ++slot_cursor_;

        if (bones.empty()) {
            const glm::mat4 ident{1.0f};
            gl::NamedBufferSubData(
                ssbo_,
                static_cast<GLintptr>(byte_offset),
                static_cast<GLsizeiptr>(sizeof(glm::mat4)),
                &ident);
            gl::BindBufferRange(
                GL_SHADER_STORAGE_BUFFER,
                1u,
                ssbo_,
                static_cast<GLintptr>(byte_offset),
                static_cast<GLsizeiptr>(sizeof(glm::mat4)));
            return true;
        }

        const std::size_t clamped_count = std::min(bones.size(), assets::kMaxBones);
        const std::size_t upload_bytes = clamped_count * sizeof(glm::mat4);
        gl::NamedBufferSubData(
            ssbo_,
            static_cast<GLintptr>(byte_offset),
            static_cast<GLsizeiptr>(upload_bytes),
            bones.data());
        gl::BindBufferRange(
            GL_SHADER_STORAGE_BUFFER,
            1u,
            ssbo_,
            static_cast<GLintptr>(byte_offset),
            static_cast<GLsizeiptr>(upload_bytes));
        return true;
    }

    [[nodiscard]] bool is_valid() const noexcept { return ssbo_ != 0u && frame_stride_ > 0u; }
    [[nodiscard]] std::size_t vram_bytes() const noexcept { return total_bytes_; }
    [[nodiscard]] std::size_t ring_frame() const noexcept { return ring_frame_; }

private:
    std::uint32_t ssbo_{0u};
    std::size_t offset_align_{256u};
    std::size_t slot_stride_{0u};
    std::size_t frame_stride_{0u};
    std::size_t total_bytes_{0u};
    std::size_t ring_frame_{0u};
    std::size_t slot_cursor_{0u};
};

}  // namespace irige::rhi
