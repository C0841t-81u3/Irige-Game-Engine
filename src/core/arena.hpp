#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <span>

namespace irige::core {

/// Fixed-capacity bump allocator for zero-malloc per-frame scratch memory.
/// Resetting at the end of a frame is a single integer write: O(1), zero fragmentation.
class LinearArena {
public:
    explicit LinearArena(std::size_t capacity_bytes)
        : capacity_(capacity_bytes) {
        if (capacity_bytes > 0) {
            data_ = static_cast<std::byte*>(std::malloc(capacity_bytes));
            if (!data_) {
                throw std::bad_alloc();
            }
        }
    }

    ~LinearArena() {
        std::free(data_);
    }

    LinearArena(const LinearArena&) = delete;
    LinearArena& operator=(const LinearArena&) = delete;

    LinearArena(LinearArena&& other) noexcept
        : data_(other.data_), capacity_(other.capacity_), offset_(other.offset_), peak_(other.peak_) {
        other.data_ = nullptr;
        other.capacity_ = 0;
        other.offset_ = 0;
        other.peak_ = 0;
    }

    LinearArena& operator=(LinearArena&& other) noexcept {
        if (this != &other) {
            std::free(data_);
            data_ = other.data_;
            capacity_ = other.capacity_;
            offset_ = other.offset_;
            peak_ = other.peak_;
            other.data_ = nullptr;
            other.capacity_ = 0;
            other.offset_ = 0;
            other.peak_ = 0;
        }
        return *this;
    }

    /// Allocates `bytes` aligned to `alignment` (must be a power of two).
    void* alloc_bytes(std::size_t bytes, std::size_t alignment = alignof(std::max_align_t)) noexcept {
        assert(alignment != 0 && (alignment & (alignment - 1)) == 0 && "Alignment must be a power of two");
        if (!data_ || alignment == 0 || (alignment & (alignment - 1)) != 0) {
            return nullptr;
        }

        const std::uintptr_t curr_addr = reinterpret_cast<std::uintptr_t>(data_) + offset_;
        const std::size_t mask = alignment - 1;
        const std::size_t rem = static_cast<std::size_t>(curr_addr & mask);
        const std::size_t pad = (rem == 0) ? 0 : (alignment - rem);
        if (pad > capacity_ - offset_) {
            assert(false && "LinearArena capacity exceeded during alignment");
            return nullptr;
        }
        const std::size_t aligned = offset_ + pad;
        assert(bytes <= capacity_ - aligned && "LinearArena capacity exceeded");
        if (bytes > capacity_ - aligned) {
            return nullptr;
        }

        void* ptr = data_ + aligned;
        offset_ = aligned + bytes;
        if (offset_ > peak_) {
            peak_ = offset_;
        }
        return ptr;
    }

    /// Allocates raw storage for `count` trivially-usable elements of `T`.
    template <typename T>
    std::span<T> alloc_array(std::size_t count) noexcept {
        if (count == 0) {
            return {};
        }
        void* raw = alloc_bytes(sizeof(T) * count, alignof(T));
        if (!raw) {
            return {};
        }
        return std::span<T>(static_cast<T*>(raw), count);
    }

    void reset() noexcept { offset_ = 0; }

    [[nodiscard]] std::size_t used_bytes() const noexcept { return offset_; }
    [[nodiscard]] std::size_t peak_bytes() const noexcept { return peak_; }
    [[nodiscard]] std::size_t capacity_bytes() const noexcept { return capacity_; }

private:
    std::byte* data_{nullptr};
    std::size_t capacity_{0};
    std::size_t offset_{0};
    std::size_t peak_{0};
};

}  // namespace irige::core
