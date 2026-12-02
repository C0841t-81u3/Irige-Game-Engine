#pragma once

#include <cstdint>
#include <string>

namespace irige::rhi {

/// Reads, compiles, and links an OpenGL 4.5 vertex + fragment shader program.
/// Returns `0` on any I/O, compile, or link error (diagnostic printed to stderr).
[[nodiscard]] std::uint32_t build_gl_program_from_files(
    const std::string& vert_path,
    const std::string& frag_path);

}  // namespace irige::rhi
