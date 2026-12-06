#include "editor/undo_stack.hpp"

#include <algorithm>
#include <cstring>

namespace irige::editor {

void UndoStack::copy_label(char (&dst)[64], std::string_view src) noexcept {
    const std::size_t n = std::min(src.size(), std::size_t{63});
    if (n > 0) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

UndoStack::UndoStack()
    : ring_(std::make_unique<UndoEntry[]>(kRingCapacity)) {
}

void UndoStack::clear() noexcept {
    start_ = 0;
    cursor_ = 0;
    end_ = 0;
    initialized_ = false;
}

void UndoStack::reset(
    const scene::SceneSnapshot& initial_snapshot,
    scene::NodeId selected_node_id,
    std::uint32_t added_node_counter) noexcept {
    start_ = 0;
    cursor_ = 0;
    end_ = 0;
    initialized_ = true;
    ring_[0].snapshot = initial_snapshot;
    ring_[0].selected_node_id = selected_node_id;
    ring_[0].added_node_counter = added_node_counter;
    ring_[0].label[0] = '\0';
}

void UndoStack::reset_from_scene(
    const scene::Scene& scene,
    const scene::Camera& cam,
    scene::NodeId selected_node_id,
    std::uint32_t added_node_counter) noexcept {
    start_ = 0;
    cursor_ = 0;
    end_ = 0;
    initialized_ = true;
    scene.capture_snapshot_into(cam, ring_[0].snapshot);
    ring_[0].selected_node_id = selected_node_id;
    ring_[0].added_node_counter = added_node_counter;
    ring_[0].label[0] = '\0';
}

std::size_t UndoStack::advance_push_slot(
    scene::NodeId selected_node_id,
    std::uint32_t added_node_counter,
    std::string_view label) noexcept {
    end_ = cursor_;
    const std::size_t next = (cursor_ + 1u) % kRingCapacity;
    if (next == start_) {
        start_ = (start_ + 1u) % kRingCapacity;
    }
    ring_[next].selected_node_id = selected_node_id;
    ring_[next].added_node_counter = added_node_counter;
    copy_label(ring_[next].label, label);
    cursor_ = next;
    end_ = next;
    return next;
}

void UndoStack::push(
    const scene::SceneSnapshot& after_snapshot,
    scene::NodeId selected_node_id,
    std::uint32_t added_node_counter,
    std::string_view label) noexcept {
    if (!initialized_) {
        reset(after_snapshot, selected_node_id, added_node_counter);
        return;
    }
    const std::size_t slot = advance_push_slot(selected_node_id, added_node_counter, label);
    ring_[slot].snapshot = after_snapshot;
}

void UndoStack::push_from_scene(
    const scene::Scene& scene,
    const scene::Camera& cam,
    scene::NodeId selected_node_id,
    std::uint32_t added_node_counter,
    std::string_view label) noexcept {
    if (!initialized_) {
        reset_from_scene(scene, cam, selected_node_id, added_node_counter);
        return;
    }
    const std::size_t slot = advance_push_slot(selected_node_id, added_node_counter, label);
    scene.capture_snapshot_into(cam, ring_[slot].snapshot);
}

const scene::SceneSnapshot* UndoStack::undo(
    scene::Scene& scene,
    scene::Camera& cam,
    scene::NodeId& out_selected_node_id,
    std::uint32_t& out_added_node_counter) noexcept {
    if (!can_undo()) {
        return nullptr;
    }
    const std::size_t prev_cursor = cursor_;
    cursor_ = (cursor_ + kRingCapacity - 1u) % kRingCapacity;
    const UndoEntry& target = ring_[cursor_];
    scene.restore_snapshot(target.snapshot, cam);
    out_selected_node_id = target.selected_node_id;
    out_added_node_counter = target.added_node_counter;
    return &ring_[prev_cursor].snapshot;
}

const scene::SceneSnapshot* UndoStack::redo(
    scene::Scene& scene,
    scene::Camera& cam,
    scene::NodeId& out_selected_node_id,
    std::uint32_t& out_added_node_counter) noexcept {
    if (!can_redo()) {
        return nullptr;
    }
    const std::size_t prev_cursor = cursor_;
    cursor_ = (cursor_ + 1u) % kRingCapacity;
    const UndoEntry& target = ring_[cursor_];
    scene.restore_snapshot(target.snapshot, cam);
    out_selected_node_id = target.selected_node_id;
    out_added_node_counter = target.added_node_counter;
    return &ring_[prev_cursor].snapshot;
}

std::size_t UndoStack::undo_count() const noexcept {
    if (!initialized_) {
        return 0u;
    }
    return (cursor_ + kRingCapacity - start_) % kRingCapacity;
}

std::size_t UndoStack::redo_count() const noexcept {
    if (!initialized_) {
        return 0u;
    }
    return (end_ + kRingCapacity - cursor_) % kRingCapacity;
}

const char* UndoStack::undo_label() const noexcept {
    return can_undo() ? ring_[cursor_].label : "";
}

const char* UndoStack::redo_label() const noexcept {
    if (!can_redo()) {
        return "";
    }
    const std::size_t next = (cursor_ + 1u) % kRingCapacity;
    return ring_[next].label;
}

const UndoEntry* UndoStack::current_entry() const noexcept {
    return initialized_ ? &ring_[cursor_] : nullptr;
}

}  // namespace irige::editor
