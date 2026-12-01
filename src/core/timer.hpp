#pragma once

#include <chrono>
#include <cstdint>

#include "irige/c_api.h"

namespace irige::core {

/// High-resolution frame timer with fixed-timestep accumulator and Rust-backed EMA telemetry.
class FrameTimer {
public:
    using Clock = std::chrono::steady_clock;

    explicit FrameTimer(double fixed_dt = 1.0 / 60.0) noexcept
        : fixed_dt_(fixed_dt), last_(Clock::now()) {}

    /// Advances frame delta time (clamped to avoid spiral of death after hitches).
    double tick() noexcept {
        const auto now = Clock::now();
        double dt = std::chrono::duration<double>(now - last_).count();
        last_ = now;
        if (dt > 0.1) {
            dt = 0.1;
        }
        delta_ = dt;
        accumulator_ += dt;

        // Delegate EMA smoothing and invariant checks to memory-safe Rust core
        irige_telemetry_update(&telemetry_, dt);
        return dt;
    }

    /// Consumes one fixed simulation step if available.
    bool consume_fixed_step() noexcept {
        if (accumulator_ >= fixed_dt_) {
            accumulator_ -= fixed_dt_;
            return true;
        }
        return false;
    }

    [[nodiscard]] double fixed_dt() const noexcept { return fixed_dt_; }
    [[nodiscard]] double delta_seconds() const noexcept { return delta_; }
    [[nodiscard]] double smoothed_ms() const noexcept { return telemetry_.smoothed_frame_ms; }
    [[nodiscard]] double smoothed_fps() const noexcept { return telemetry_.smoothed_fps; }
    [[nodiscard]] std::uint64_t frame_count() const noexcept { return telemetry_.frame_index; }

private:
    double fixed_dt_;
    Clock::time_point last_;
    double delta_{0.0};
    double accumulator_{0.0};
    IrigeTelemetryProbe telemetry_{};
};

}  // namespace irige::core
