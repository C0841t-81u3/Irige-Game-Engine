#pragma once

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string_view>

namespace irige::assets::detail {

inline void copy_cstr(char* dst, std::size_t cap, std::string_view src) noexcept {
    if (cap == 0u) {
        return;
    }
    const std::size_t n = std::min(src.size(), cap - 1u);
    if (n > 0u) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

inline bool match_slot_path(
    const char* slot_path,
    const char* slot_alias,
    std::string_view query) noexcept {
    if (query.empty()) {
        return false;
    }
    if (slot_path && slot_path[0] != '\0' && std::string_view(slot_path) == query) {
        return true;
    }
    if (slot_alias && slot_alias[0] != '\0' && std::string_view(slot_alias) == query) {
        return true;
    }
    return false;
}

}  // namespace irige::assets::detail
