#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string_view>

#include "irige/script_api.h"

namespace irige::scripting::detail {

void copy_str(char* dst, std::size_t cap, std::string_view src) noexcept;
[[nodiscard]] std::uint64_t current_pid() noexcept;
[[nodiscard]] void* open_shared_lib(const std::filesystem::path& path, char* err_buf, std::size_t err_cap) noexcept;
void close_shared_lib(void* handle) noexcept;
[[nodiscard]] IrigeScriptEntryFn lookup_entry_fn(
    void* handle,
    const char* symbol,
    char* err_buf,
    std::size_t err_cap) noexcept;
[[nodiscard]] bool resolve_library_file(
    std::string_view raw_path,
    const std::filesystem::path& base_dir,
    std::filesystem::path& out_path);

}  // namespace irige::scripting::detail
