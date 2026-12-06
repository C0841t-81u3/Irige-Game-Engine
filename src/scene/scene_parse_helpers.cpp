#include "scene/scene_parse_helpers.hpp"

#include <charconv>
#include <cmath>
#include <cstdlib>

namespace irige::scene::detail {

std::string_view trim_view(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

bool parse_quoted_or_raw(std::string_view val, std::string& out_str) {
    val = trim_view(val);
    if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
        val.remove_prefix(1);
        val.remove_suffix(1);
        out_str.clear();
        out_str.reserve(val.size());
        for (std::size_t i = 0; i < val.size(); ++i) {
            if (val[i] == '\\' && i + 1 < val.size()) {
                ++i;
            }
            out_str.push_back(val[i]);
        }
        return true;
    }
    out_str.assign(val);
    return true;
}

bool parse_bool_val(std::string_view val, bool& out_val) noexcept {
    val = trim_view(val);
    if (val == "true" || val == "1") {
        out_val = true;
        return true;
    }
    if (val == "false" || val == "0") {
        out_val = false;
        return true;
    }
    return false;
}

bool parse_float_val(std::string_view val, float& out_val) noexcept {
    val = trim_view(val);
    if (val.empty()) {
        return false;
    }
    std::string tmp(val);
    char* end = nullptr;
    const float parsed = std::strtof(tmp.c_str(), &end);
    if (end == tmp.c_str() || *end != '\0' || !std::isfinite(parsed)) {
        return false;
    }
    out_val = parsed;
    return true;
}

bool parse_u32_val(std::string_view val, std::uint32_t& out_val) noexcept {
    val = trim_view(val);
    if (val.empty()) {
        return false;
    }
    std::uint32_t parsed = 0;
    const auto [ptr, ec] = std::from_chars(val.data(), val.data() + val.size(), parsed);
    if (ec != std::errc{} || ptr != val.data() + val.size()) {
        return false;
    }
    out_val = parsed;
    return true;
}

bool parse_i32_val(std::string_view val, std::int32_t& out_val) noexcept {
    val = trim_view(val);
    if (val.empty()) {
        return false;
    }
    std::int32_t parsed = 0;
    const auto [ptr, ec] = std::from_chars(val.data(), val.data() + val.size(), parsed);
    if (ec != std::errc{} || ptr != val.data() + val.size()) {
        return false;
    }
    out_val = parsed;
    return true;
}

bool parse_vec3_val(std::string_view val, glm::vec3& out_vec) noexcept {
    const std::size_t c1 = val.find(',');
    if (c1 == std::string_view::npos) {
        return false;
    }
    const std::size_t c2 = val.find(',', c1 + 1);
    if (c2 == std::string_view::npos) {
        return false;
    }
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    if (!parse_float_val(val.substr(0, c1), x) ||
        !parse_float_val(val.substr(c1 + 1, c2 - c1 - 1), y) ||
        !parse_float_val(val.substr(c2 + 1), z)) {
        return false;
    }
    out_vec = glm::vec3{x, y, z};
    return true;
}

bool parse_quality_val(std::string_view val, rhi::QualityPreset& out_q) noexcept {
    val = trim_view(val);
    if (val == "Low") {
        out_q = rhi::QualityPreset::Low;
        return true;
    }
    if (val == "Medium") {
        out_q = rhi::QualityPreset::Medium;
        return true;
    }
    if (val == "High") {
        out_q = rhi::QualityPreset::High;
        return true;
    }
    if (val == "Ultra") {
        out_q = rhi::QualityPreset::Ultra;
        return true;
    }
    return false;
}

bool parse_node_type_val(std::string_view val, NodeType& out_type) noexcept {
    val = trim_view(val);
    if (val == "Root") {
        out_type = NodeType::Root;
        return true;
    }
    if (val == "Camera3D" || val == "Camera") {
        out_type = NodeType::Camera;
        return true;
    }
    if (val == "SunLight" || val == "DirectionalLight") {
        out_type = NodeType::DirectionalLight;
        return true;
    }
    if (val == "Terrain") {
        out_type = NodeType::Terrain;
        return true;
    }
    if (val == "EntitySwarm") {
        out_type = NodeType::EntitySwarm;
        return true;
    }
    if (val == "MeshInstance") {
        out_type = NodeType::MeshInstance;
        return true;
    }
    if (val == "CharacterBody3D") {
        out_type = NodeType::CharacterBody3D;
        return true;
    }
    if (val == "AudioSource3D" || val == "AudioStreamPlayer3D") {
        out_type = NodeType::AudioSource3D;
        return true;
    }
    if (val == "Node3D" || val == "Empty") {
        out_type = NodeType::Empty;
        return true;
    }
    return false;
}

bool extract_header_attr(std::string_view header, std::string_view key, std::string& out_val) {
    std::string pattern(key);
    pattern.push_back('=');
    std::size_t pos = header.find(pattern);
    while (pos != std::string_view::npos) {
        if (pos == 0 || header[pos - 1] == ' ' || header[pos - 1] == '\t') {
            std::string_view rest = header.substr(pos + pattern.size());
            rest = trim_view(rest);
            if (!rest.empty() && rest.front() == '"') {
                std::string unescaped;
                std::size_t i = 1;
                while (i < rest.size()) {
                    if (rest[i] == '\\' && i + 1 < rest.size()) {
                        unescaped.push_back(rest[i + 1]);
                        i += 2;
                    } else if (rest[i] == '"') {
                        out_val = std::move(unescaped);
                        return true;
                    } else {
                        unescaped.push_back(rest[i]);
                        ++i;
                    }
                }
                return false;
            }
            const std::size_t sp = rest.find_first_of(" \t]");
            out_val.assign(rest.substr(0, sp));
            return true;
        }
        pos = header.find(pattern, pos + 1);
    }
    return false;
}

std::uint32_t sanitize_shadow_res(std::uint32_t res) noexcept {
    if (res <= 1024u) return 1024u;
    if (res <= 2048u) return 2048u;
    return 4096u;
}

}  // namespace irige::scene::detail
