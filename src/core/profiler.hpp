#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace irige::core {

/// Fixed set of CPU engine passes tracked by `FrameProfiler`.
enum class ProfilePass : std::size_t {
    EcsStep = 0,
    Physics,
    Animation,
    Audio,
    CullAndPack,
    GpuCull,
    ShadowPass,
    ColorPass,
    EditorUi,
    TotalFrame,
    Count,
};

inline constexpr std::size_t kProfilePassCount = static_cast<std::size_t>(ProfilePass::Count);

[[nodiscard]] inline constexpr const char* profile_pass_name(ProfilePass pass) noexcept {
    switch (pass) {
        case ProfilePass::EcsStep:     return "ECS Step";
        case ProfilePass::Physics:     return "Physics";
        case ProfilePass::Animation:   return "Animation";
        case ProfilePass::Audio:       return "Audio";
        case ProfilePass::CullAndPack: return "Cull & Pack";
        case ProfilePass::GpuCull:     return "GPU Cull";
        case ProfilePass::ShadowPass:  return "Shadow Pass";
        case ProfilePass::ColorPass:   return "Color Pass";
        case ProfilePass::EditorUi:    return "Editor UI";
        case ProfilePass::TotalFrame:  return "Total Frame";
        case ProfilePass::Count:       return "Unknown";
    }
    return "Unknown";
}

struct PassTimingStats {
    double raw_ms{0.0};
    double smoothed_ms{0.0};
    double peak_ms{0.0};
    double accum_ms{0.0};
};

/// Zero-allocation per-pass CPU frame profiler with exponential moving average smoothing.
class FrameProfiler {
public:
    using Clock = std::chrono::steady_clock;

    static constexpr double kEmaAlpha = 0.08;

    void begin_frame() noexcept {
        for (auto& p : passes_) {
            p.accum_ms = 0.0;
        }
        frame_start_ = Clock::now();
        frame_active_ = true;
    }

    void add_sample(ProfilePass pass, double ms) noexcept {
        const std::size_t idx = static_cast<std::size_t>(pass);
        if (idx >= kProfilePassCount || !std::isfinite(ms) || ms < 0.0) {
            return;
        }
        passes_[idx].accum_ms += ms;
    }

    void end_frame() noexcept {
        if (frame_active_) {
            const auto now = Clock::now();
            const double total_ms =
                std::chrono::duration<double, std::milli>(now - frame_start_).count();
            const std::size_t total_idx = static_cast<std::size_t>(ProfilePass::TotalFrame);
            if (passes_[total_idx].accum_ms <= 0.0 && std::isfinite(total_ms) && total_ms >= 0.0) {
                passes_[total_idx].accum_ms = total_ms;
            }
            frame_active_ = false;
        }

        for (auto& p : passes_) {
            p.raw_ms = p.accum_ms;
            if (p.smoothed_ms <= 0.0) {
                p.smoothed_ms = p.raw_ms;
            } else {
                p.smoothed_ms = p.smoothed_ms * (1.0 - kEmaAlpha) + p.raw_ms * kEmaAlpha;
            }
            if (p.raw_ms > p.peak_ms) {
                p.peak_ms = p.raw_ms;
            }
        }
        ++frame_count_;
    }

    void reset() noexcept {
        passes_ = {};
        frame_count_ = 0;
        frame_active_ = false;
    }

    [[nodiscard]] const PassTimingStats& stats(ProfilePass pass) const noexcept {
        const std::size_t idx = static_cast<std::size_t>(pass);
        return passes_[std::min(idx, kProfilePassCount - 1u)];
    }

    [[nodiscard]] std::uint64_t frame_count() const noexcept { return frame_count_; }

private:
    std::array<PassTimingStats, kProfilePassCount> passes_{};
    Clock::time_point frame_start_{Clock::now()};
    std::uint64_t frame_count_{0};
    bool frame_active_{false};
};

/// RAII timer scope adding elapsed CPU milliseconds into `FrameProfiler` with zero allocations.
class ScopedProfilePass {
public:
    ScopedProfilePass(FrameProfiler* profiler, ProfilePass pass) noexcept
        : profiler_(profiler),
          pass_(pass),
          start_(profiler ? FrameProfiler::Clock::now() : FrameProfiler::Clock::time_point{}) {}

    ~ScopedProfilePass() {
        if (profiler_) {
            const double ms = std::chrono::duration<double, std::milli>(
                FrameProfiler::Clock::now() - start_).count();
            profiler_->add_sample(pass_, ms);
        }
    }

    ScopedProfilePass(const ScopedProfilePass&) = delete;
    ScopedProfilePass& operator=(const ScopedProfilePass&) = delete;

private:
    FrameProfiler* profiler_{nullptr};
    ProfilePass pass_{ProfilePass::TotalFrame};
    FrameProfiler::Clock::time_point start_{};
};

}  // namespace irige::core
