#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string_view>

#include "irige/script_api.h"

namespace irige::editor {

struct LogEntry {
    IrigeLogLevel level{IRIGE_LOG_INFO};
    double timestamp_sec{0.0};
    char message[256]{};
};

/// Fixed-capacity ring buffer for engine/script console logs (zero per-frame heap allocation).
class ConsoleLog {
public:
    static constexpr std::size_t kCapacity = 512;

    void push(IrigeLogLevel level, double timestamp_sec, std::string_view msg, bool echo_stdout = true) noexcept {
        LogEntry& slot = entries_[write_idx_];
        slot.level = level;
        slot.timestamp_sec = timestamp_sec;

        const std::size_t n = std::min(msg.size(), sizeof(slot.message) - 1);
        if (n > 0) {
            std::memcpy(slot.message, msg.data(), n);
        }
        slot.message[n] = '\0';

        write_idx_ = (write_idx_ + 1) % kCapacity;
        if (count_ < kCapacity) {
            ++count_;
        }
        ++sequence_;

        if (echo_stdout) {
            const char* tag = level == IRIGE_LOG_ERROR ? "[ERROR] " : (level == IRIGE_LOG_WARN ? "[WARN] " : "[INFO] ");
            if (level == IRIGE_LOG_ERROR) {
                std::cerr << tag << slot.message << "\n";
            } else {
                std::cout << tag << slot.message << "\n";
            }
        }
    }

    void clear() noexcept {
        write_idx_ = 0;
        count_ = 0;
        ++sequence_;
    }

    [[nodiscard]] std::size_t count() const noexcept { return count_; }
    [[nodiscard]] std::uint64_t sequence() const noexcept { return sequence_; }

    /// Returns entry in chronological order (0 = oldest retained, count() - 1 = newest).
    [[nodiscard]] const LogEntry& at(std::size_t chronological_index) const noexcept {
        const std::size_t start = (count_ < kCapacity) ? 0 : write_idx_;
        const std::size_t idx = (start + chronological_index) % kCapacity;
        return entries_[idx];
    }

private:
    std::array<LogEntry, kCapacity> entries_{};
    std::size_t write_idx_{0};
    std::size_t count_{0};
    std::uint64_t sequence_{0};
};

}  // namespace irige::editor
