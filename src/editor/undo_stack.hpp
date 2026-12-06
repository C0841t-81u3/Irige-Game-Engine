#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>

#include "scene/camera.hpp"
#include "scene/scene.hpp"

namespace irige::editor {

struct UndoEntry {
    scene::SceneSnapshot snapshot{};
    scene::NodeId selected_node_id{scene::kInvalidNodeId};
    std::uint32_t added_node_counter{1};
    char label[64]{};
};

/// Fixed-capacity ring-buffered Editor Undo/Redo history (`kMaxUndoEntries = 64`).
/// Pre-allocates the circular buffer once on construction so every `reset`, `push`,
/// `undo`, and `redo` executes with strictly zero heap allocations.
class UndoStack {
public:
    static constexpr std::size_t kMaxUndoEntries = 64;
    static constexpr std::size_t kRingCapacity = kMaxUndoEntries + 1;

    UndoStack();
    ~UndoStack() = default;

    UndoStack(const UndoStack&) = delete;
    UndoStack& operator=(const UndoStack&) = delete;

    void clear() noexcept;

    void reset(
        const scene::SceneSnapshot& initial_snapshot,
        scene::NodeId selected_node_id,
        std::uint32_t added_node_counter) noexcept;

    void reset_from_scene(
        const scene::Scene& scene,
        const scene::Camera& cam,
        scene::NodeId selected_node_id,
        std::uint32_t added_node_counter) noexcept;

    void push(
        const scene::SceneSnapshot& after_snapshot,
        scene::NodeId selected_node_id,
        std::uint32_t added_node_counter,
        std::string_view label) noexcept;

    void push_from_scene(
        const scene::Scene& scene,
        const scene::Camera& cam,
        scene::NodeId selected_node_id,
        std::uint32_t added_node_counter,
        std::string_view label) noexcept;

    /// Steps backward one entry; returns pointer to the previous state's snapshot inside the ring
    /// (valid until the next mutating call) for zero-copy runtime diff synchronization, or nullptr if empty.
    [[nodiscard]] const scene::SceneSnapshot* undo(
        scene::Scene& scene,
        scene::Camera& cam,
        scene::NodeId& out_selected_node_id,
        std::uint32_t& out_added_node_counter) noexcept;

    /// Steps forward one entry; returns pointer to the pre-redo state's snapshot inside the ring,
    /// or nullptr if no redo steps remain.
    [[nodiscard]] const scene::SceneSnapshot* redo(
        scene::Scene& scene,
        scene::Camera& cam,
        scene::NodeId& out_selected_node_id,
        std::uint32_t& out_added_node_counter) noexcept;

    [[nodiscard]] bool can_undo() const noexcept { return undo_count() > 0; }
    [[nodiscard]] bool can_redo() const noexcept { return redo_count() > 0; }
    [[nodiscard]] std::size_t undo_count() const noexcept;
    [[nodiscard]] std::size_t redo_count() const noexcept;
    [[nodiscard]] const char* undo_label() const noexcept;
    [[nodiscard]] const char* redo_label() const noexcept;
    [[nodiscard]] const UndoEntry* current_entry() const noexcept;

private:
    static void copy_label(char (&dst)[64], std::string_view src) noexcept;
    std::size_t advance_push_slot(
        scene::NodeId selected_node_id,
        std::uint32_t added_node_counter,
        std::string_view label) noexcept;

    std::unique_ptr<UndoEntry[]> ring_{};
    std::size_t start_{0};
    std::size_t cursor_{0};
    std::size_t end_{0};
    bool initialized_{false};
};

}  // namespace irige::editor
