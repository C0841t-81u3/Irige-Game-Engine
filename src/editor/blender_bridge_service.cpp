#include "editor/blender_bridge_service.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "editor/panels/editor_panel.hpp"

namespace irige::editor {

namespace {

void copy_cstr(char* dst, std::size_t cap, std::string_view src) noexcept {
    if (cap == 0u) {
        return;
    }
    const std::size_t n = std::min(src.size(), cap - 1u);
    if (n > 0u) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

[[nodiscard]] std::string_view trim_sv(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) {
        s.remove_prefix(1u);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
        s.remove_suffix(1u);
    }
    return s;
}

[[nodiscard]] bool parse_u64_strict(std::string_view s, std::uint64_t& out) noexcept {
    if (s.empty() || s.size() > 20u) {
        return false;
    }
    std::uint64_t val = 0u;
    for (const char c : s) {
        if (c < '0' || c > '9') {
            return false;
        }
        const std::uint64_t digit = static_cast<std::uint64_t>(c - '0');
        if (val > (UINT64_MAX - digit) / 10u) {
            return false;
        }
        val = val * 10u + digit;
    }
    out = val;
    return true;
}

[[nodiscard]] bool parse_float_strict(std::string_view s, float& out) noexcept {
    s = trim_sv(s);
    if (s.empty() || s.size() >= 64u) {
        return false;
    }
    char buf[64];
    std::memcpy(buf, s.data(), s.size());
    buf[s.size()] = '\0';
    char* end = nullptr;
    const float v = std::strtof(buf, &end);
    if (end == buf || *end != '\0' || !std::isfinite(v)) {
        return false;
    }
    out = v;
    return true;
}

[[nodiscard]] bool parse_vec3_strict(std::string_view s, glm::vec3& out) noexcept {
    const std::size_t c1 = s.find(',');
    if (c1 == std::string_view::npos) {
        return false;
    }
    const std::size_t c2 = s.find(',', c1 + 1u);
    if (c2 == std::string_view::npos) {
        return false;
    }
    if (s.find(',', c2 + 1u) != std::string_view::npos) {
        return false;
    }
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    if (!parse_float_strict(s.substr(0u, c1), x) ||
        !parse_float_strict(s.substr(c1 + 1u, c2 - c1 - 1u), y) ||
        !parse_float_strict(s.substr(c2 + 1u), z)) {
        return false;
    }
    out = glm::vec3{x, y, z};
    return true;
}

}  // namespace

void BlenderBridgeService::configure(const std::filesystem::path& project_root) {
    project_root_ = project_root;
    if (project_root_.empty()) {
        manifest_path_.clear();
    } else {
        manifest_path_ = project_root_ / ".irige_bridge" / "sync_manifest.txt";
    }
    last_mtime_ = {};
    last_file_size_ = 0u;
    has_mtime_ = false;
    poll_accum_sec_ = 0.0;
    last_applied_seq_ = 0u;
}

void BlenderBridgeService::register_service(core::EngineServiceRegistry& registry) noexcept {
    if (bound_registry_ == &registry) {
        return;
    }
    if (bound_registry_) {
        bound_registry_->unregister_service(core::EngineServiceId::BlenderBridge);
        bound_registry_ = nullptr;
    }
    bound_registry_ = &registry;
    service_adapter_.bind("BlenderBridgeService", this);
    registry.register_service(core::EngineServiceId::BlenderBridge, &service_adapter_);
}

void BlenderBridgeService::shutdown() noexcept {
    if (bound_registry_) {
        core::EngineServiceRegistry* reg = bound_registry_;
        bound_registry_ = nullptr;
        reg->unregister_service(core::EngineServiceId::BlenderBridge);
    }
    has_mtime_ = false;
    last_file_size_ = 0u;
    poll_accum_sec_ = 0.0;
}

bool BlenderBridgeService::parse_manifest(
    std::string_view text,
    BridgeSyncPacket& out_packet) noexcept {
    out_packet.seq = 0u;
    out_packet.action = BridgeAction::None;
    out_packet.node_count = 0u;

    BridgeSyncNode current{};
    bool in_node = false;
    bool has_node_name = false;

    const auto flush_current = [&]() noexcept -> bool {
        if (!in_node) {
            return true;
        }
        if (!has_node_name) {
            return false;
        }
        if (out_packet.node_count >= BridgeSyncPacket::kMaxNodes) {
            return true;
        }
        out_packet.nodes[out_packet.node_count++] = current;
        current = BridgeSyncNode{};
        in_node = false;
        has_node_name = false;
        return true;
    };

    std::size_t pos = 0u;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? text.size() : nl;
        const std::string_view line = trim_sv(text.substr(pos, end - pos));
        pos = (nl == std::string_view::npos) ? text.size() : (nl + 1u);

        if (line.empty() || line.front() == '#' || line.front() == ';') {
            continue;
        }
        if (line == "[node]" || line == "[object]" || line == "---") {
            if (!flush_current()) {
                return false;
            }
            in_node = true;
            continue;
        }

        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) {
            return false;
        }
        const std::string_view key = trim_sv(line.substr(0u, eq));
        const std::string_view val = trim_sv(line.substr(eq + 1u));
        if (key.empty()) {
            return false;
        }

        if (key == "seq") {
            std::uint64_t parsed_seq = 0u;
            if (!parse_u64_strict(val, parsed_seq) || parsed_seq == 0u) {
                return false;
            }
            out_packet.seq = parsed_seq;
        } else if (key == "action") {
            if (val == "sync_model") {
                out_packet.action = BridgeAction::SyncModel;
            } else if (val == "sync_scene") {
                out_packet.action = BridgeAction::SyncScene;
            } else {
                return false;
            }
        } else if (key == "node_name") {
            if (val.empty()) {
                return false;
            }
            if (in_node && has_node_name && !flush_current()) {
                return false;
            }
            in_node = true;
            has_node_name = true;
            copy_cstr(current.node_name, sizeof(current.node_name), val);
        } else if (key == "asset_path") {
            if (val.empty()) {
                return false;
            }
            in_node = true;
            copy_cstr(current.asset_path, sizeof(current.asset_path), val);
        } else if (key == "position") {
            glm::vec3 v{0.0f};
            if (!parse_vec3_strict(val, v)) {
                return false;
            }
            in_node = true;
            current.position = v;
            current.has_position = true;
        } else if (key == "rotation_deg") {
            glm::vec3 v{0.0f};
            if (!parse_vec3_strict(val, v)) {
                return false;
            }
            in_node = true;
            current.rotation_deg = v;
            current.has_rotation = true;
        } else if (key == "scale") {
            glm::vec3 v{1.0f};
            if (!parse_vec3_strict(val, v)) {
                return false;
            }
            in_node = true;
            current.scale = glm::max(v, glm::vec3{0.01f});
            current.has_scale = true;
        }
    }

    if (!flush_current()) {
        return false;
    }

    return out_packet.seq > 0u &&
           out_packet.action != BridgeAction::None &&
           out_packet.node_count > 0u;
}

bool BlenderBridgeService::apply_packet(const BridgeSyncPacket& packet, EditorContext& ctx) {
    if (!ctx.runtime || packet.seq == 0u || packet.seq <= last_applied_seq_ || packet.node_count == 0u) {
        return false;
    }
    if (ctx.runtime->simulation_state() != runtime::SimulationState::Stopped) {
        return false;
    }

    auto& sc = ctx.runtime->scene();
    std::size_t synced_count = 0u;

    for (std::size_t i = 0u; i < packet.node_count; ++i) {
        const BridgeSyncNode& item = packet.nodes[i];
        if (item.node_name[0] == '\0') {
            continue;
        }

        scene::SceneNode* node = sc.find_node_by_name(item.node_name);
        const bool spawned = (node == nullptr);
        if (!node) {
            const scene::NodeId created = sc.add_node(
                item.node_name, scene::NodeType::MeshInstance, sc.root_id());
            if (created == scene::kInvalidNodeId) {
                char warn_buf[160];
                std::snprintf(warn_buf, sizeof(warn_buf),
                              "[Bridge] Scene node limit reached; skipped '%s'",
                              item.node_name);
                ctx.log_message(IRIGE_LOG_WARN, warn_buf);
                continue;
            }
            node = sc.find_node(created);
            if (!node) {
                continue;
            }
            if (!item.has_position) {
                node->transform.position = glm::vec3{
                    0.0f,
                    ctx.runtime->sample_terrain_height(0.0f, 0.0f),
                    0.0f,
                };
            }
        }

        if (item.has_position) {
            node->transform.position = item.position;
        }
        if (item.has_rotation) {
            node->transform.rotation_deg = item.rotation_deg;
        }
        if (item.has_scale) {
            node->transform.scale = glm::max(item.scale, glm::vec3{0.01f});
        }

        if (node->id == sc.sun_node_id()) {
            sc.sync_to_sun_from_node();
        } else if (node->id == sc.camera_node_id()) {
            sc.sync_to_camera(ctx.runtime->camera());
        } else if (node->type == scene::NodeType::CharacterBody3D) {
            node->character_state.position[0] = node->transform.position.x;
            node->character_state.position[1] = node->transform.position.y;
            node->character_state.position[2] = node->transform.position.z;
        }

        if (item.asset_path[0] != '\0') {
            if (ctx.pipeline) {
                (void)ctx.pipeline->invalidate_and_reload_model_async(*node, item.asset_path, ctx.runtime);
            } else {
                scene::Scene::set_node_asset(*node, item.asset_path);
            }
        } else if (spawned) {
            node->model_cache_idx = -1;
        }

        ctx.selected_node_id = node->id;
        ++synced_count;

        char log_buf[192];
        std::snprintf(log_buf, sizeof(log_buf), "[Bridge] Synced %s from Blender", node->name);
        ctx.log_message(IRIGE_LOG_INFO, log_buf);
    }

    if (synced_count == 0u) {
        return false;
    }

    last_applied_seq_ = packet.seq;
    ++total_syncs_;
    ctx.runtime->mark_colliders_dirty();
    ctx.mark_scene_dirty();
    ctx.refresh_assets();
    ctx.record_undo((packet.node_count > 1u) ? "Blender Sync Scene" : "Blender Sync Model");
    return true;
}

bool BlenderBridgeService::poll(double dt, EditorContext& ctx) {
    if (!watching_ || manifest_path_.empty() || !ctx.runtime) {
        return false;
    }

    poll_accum_sec_ += std::max(dt, 0.0);
    if (poll_accum_sec_ < poll_interval_sec_) {
        return false;
    }
    poll_accum_sec_ = std::fmod(poll_accum_sec_, poll_interval_sec_);

    std::error_code ec;
    const auto mtime = std::filesystem::last_write_time(manifest_path_, ec);
    if (ec) {
        has_mtime_ = false;
        last_file_size_ = 0u;
        return false;
    }
    const std::uintmax_t file_size = std::filesystem::file_size(manifest_path_, ec);
    if (ec) {
        return false;
    }
    if (has_mtime_ && mtime == last_mtime_ && file_size == last_file_size_) {
        return false;
    }

    if (ctx.runtime->simulation_state() != runtime::SimulationState::Stopped) {
        return false;
    }

    last_mtime_ = mtime;
    last_file_size_ = file_size;
    has_mtime_ = true;

#if defined(_WIN32)
    std::FILE* fp = _wfopen(manifest_path_.c_str(), L"rb");
#else
    std::FILE* fp = std::fopen(manifest_path_.c_str(), "rb");
#endif
    if (!fp) {
        return false;
    }

    const std::size_t n = std::fread(read_buf_.data(), 1u, read_buf_.size() - 1u, fp);
    std::fclose(fp);
    read_buf_[n] = '\0';

    if (!parse_manifest(std::string_view(read_buf_.data(), n), parsed_packet_)) {
        ctx.log_message(IRIGE_LOG_WARN, "[Bridge] Ignored malformed Blender sync manifest");
        return false;
    }

    if (parsed_packet_.seq <= last_applied_seq_) {
        return false;
    }

    return apply_packet(parsed_packet_, ctx);
}

}  // namespace irige::editor
