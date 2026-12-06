#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include <glm/vec3.hpp>

#include "scene/scene.hpp"

namespace irige::scene::detail {

[[nodiscard]] std::string_view trim_view(std::string_view sv) noexcept;
[[nodiscard]] bool parse_quoted_or_raw(std::string_view val, std::string& out_str);
[[nodiscard]] bool parse_bool_val(std::string_view val, bool& out_val) noexcept;
[[nodiscard]] bool parse_float_val(std::string_view val, float& out_val) noexcept;
[[nodiscard]] bool parse_u32_val(std::string_view val, std::uint32_t& out_val) noexcept;
[[nodiscard]] bool parse_i32_val(std::string_view val, std::int32_t& out_val) noexcept;
[[nodiscard]] bool parse_vec3_val(std::string_view val, glm::vec3& out_vec) noexcept;
[[nodiscard]] bool parse_quality_val(std::string_view val, rhi::QualityPreset& out_q) noexcept;
[[nodiscard]] bool parse_node_type_val(std::string_view val, NodeType& out_type) noexcept;
bool extract_header_attr(std::string_view header, std::string_view key, std::string& out_val);
[[nodiscard]] std::uint32_t sanitize_shadow_res(std::uint32_t res) noexcept;

}  // namespace irige::scene::detail
