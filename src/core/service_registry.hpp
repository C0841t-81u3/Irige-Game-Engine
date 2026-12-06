#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace irige::core {

/// Well-known in-process engine service slots (fixed array, zero heap overhead).
enum class EngineServiceId : std::uint8_t {
    Scene = 0,
    Physics,
    Audio,
    Animation,
    Script,
    AssetStreaming,
    Render,
    Count
};

/// Lightweight in-process microservice contract with deterministic init/shutdown lifecycle.
/// Hot 60 FPS update paths invoke concrete typed subsystems directly with zero IPC or allocations.
class IService {
public:
    virtual ~IService() = default;

    [[nodiscard]] virtual const char* service_name() const noexcept = 0;
    virtual void shutdown() noexcept = 0;
};

/// Non-owning typed adapter binding an arbitrary engine subsystem to `IService` cleanly.
template <typename T, void (T::*ShutdownFn)() noexcept = nullptr>
class ServiceAdapter final : public IService {
public:
    ServiceAdapter() noexcept = default;
    ServiceAdapter(const char* name, T* instance) noexcept
        : name_(name), instance_(instance) {}

    void bind(const char* name, T* instance) noexcept {
        name_ = name;
        instance_ = instance;
    }

    [[nodiscard]] const char* service_name() const noexcept override {
        return name_ ? name_ : "UnnamedService";
    }

    void shutdown() noexcept override {
        if constexpr (ShutdownFn != nullptr) {
            if (instance_) {
                (instance_->*ShutdownFn)();
            }
        }
    }

    [[nodiscard]] T* instance() const noexcept { return instance_; }

private:
    const char* name_{"UnnamedService"};
    T* instance_{nullptr};
};

/// Fixed-capacity in-process service registry coordinating engine subsystems in deterministic order.
class EngineServiceRegistry {
public:
    static constexpr std::size_t kMaxServices = 16u;

    EngineServiceRegistry() noexcept = default;

    void clear() noexcept {
        ordered_.fill(nullptr);
        by_id_.fill(nullptr);
        count_ = 0u;
    }

    bool register_service(EngineServiceId id, IService* service) noexcept {
        if (!service || count_ >= kMaxServices) {
            return false;
        }
        const auto slot = static_cast<std::size_t>(id);
        if (slot < by_id_.size()) {
            if (by_id_[slot] == service) {
                return true;
            }
            by_id_[slot] = service;
        }
        for (std::size_t i = 0u; i < count_; ++i) {
            if (ordered_[i] == service) {
                return true;
            }
        }
        ordered_[count_++] = service;
        return true;
    }

    [[nodiscard]] IService* find_service(EngineServiceId id) const noexcept {
        const auto slot = static_cast<std::size_t>(id);
        return (slot < by_id_.size()) ? by_id_[slot] : nullptr;
    }

    void unregister_service(EngineServiceId id) noexcept {
        const auto slot = static_cast<std::size_t>(id);
        if (slot >= by_id_.size()) {
            return;
        }
        IService* target = by_id_[slot];
        by_id_[slot] = nullptr;
        if (!target) {
            return;
        }
        for (std::size_t i = 0u; i < count_; ++i) {
            if (ordered_[i] == target) {
                for (std::size_t j = i; j + 1u < count_; ++j) {
                    ordered_[j] = ordered_[j + 1u];
                }
                ordered_[--count_] = nullptr;
                break;
            }
        }
    }

    [[nodiscard]] std::size_t service_count() const noexcept { return count_; }

    [[nodiscard]] IService* service_at(std::size_t index) const noexcept {
        return (index < count_) ? ordered_[index] : nullptr;
    }

    /// Shuts down registered services in strict reverse initialization order.
    void shutdown_all() noexcept {
        for (std::size_t i = count_; i > 0u; --i) {
            if (IService* svc = ordered_[i - 1u]) {
                svc->shutdown();
            }
        }
        clear();
    }

private:
    std::array<IService*, kMaxServices> ordered_{};
    std::array<IService*, static_cast<std::size_t>(EngineServiceId::Count)> by_id_{};
    std::size_t count_{0u};
};

}  // namespace irige::core
