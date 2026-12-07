#include "rhi/shader_utils.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string_view>

#include "rhi/gl_loader.hpp"

namespace irige::rhi {

namespace {

std::string read_text_file_with_includes(const std::filesystem::path& path, int depth = 0) {
    if (depth > 8) {
        std::cerr << "[RHI] Shader include recursion limit exceeded: " << path.string() << "\n";
        return {};
    }
    std::ifstream file(path, std::ios::in | std::ios::binary);
    if (!file) {
        std::cerr << "[RHI] Failed to open shader file: " << path.string() << "\n";
        return {};
    }

    const std::filesystem::path parent_dir = path.parent_path();
    std::string out;
    std::string line;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        std::string_view sv(line);
        while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) {
            sv.remove_prefix(1);
        }
        constexpr std::string_view kIncPrefix = "#include \"";
        if (sv.rfind(kIncPrefix, 0) == 0) {
            const std::size_t q_end = sv.find('"', kIncPrefix.size());
            if (q_end != std::string_view::npos) {
                const std::string_view inc_rel = sv.substr(kIncPrefix.size(), q_end - kIncPrefix.size());
                const std::filesystem::path inc_path = parent_dir / inc_rel;
                const std::string inc_src = read_text_file_with_includes(inc_path, depth + 1);
                if (inc_src.empty()) {
                    return {};
                }
                out.append(inc_src);
                out.push_back('\n');
                continue;
            }
        }
        out.append(line);
        out.push_back('\n');
    }
    return out;
}

std::string read_text_file(const std::string& path) {
    return read_text_file_with_includes(std::filesystem::path(path), 0);
}

GLuint compile_shader(GLenum type, const std::string& source, const char* label) {
    GLuint shader = gl::CreateShader(type);
    const char* src = source.c_str();
    gl::ShaderSource(shader, 1, &src, nullptr);
    gl::CompileShader(shader);

    GLint ok = 0;
    gl::GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024]{};
        gl::GetShaderInfoLog(shader, sizeof(log), nullptr, log);
        std::cerr << "[RHI] Shader compile error (" << label << "):\n" << log << "\n";
        gl::DeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint link_program_stages(GLuint s0, GLuint s1) {
    GLuint program = gl::CreateProgram();
    gl::AttachShader(program, s0);
    if (s1 != 0) {
        gl::AttachShader(program, s1);
    }
    gl::LinkProgram(program);
    gl::DeleteShader(s0);
    if (s1 != 0) {
        gl::DeleteShader(s1);
    }

    GLint linked = 0;
    gl::GetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[1024]{};
        gl::GetProgramInfoLog(program, sizeof(log), nullptr, log);
        std::cerr << "[RHI/GL] Program link error:\n" << log << "\n";
        gl::DeleteProgram(program);
        return 0;
    }
    return program;
}

}  // namespace

std::uint32_t build_gl_program_from_files(
    const std::string& vert_path,
    const std::string& frag_path) {
    if (!gl::CreateShader || !gl::CreateProgram) {
        return 0;
    }

    const std::string vert_src = read_text_file(vert_path);
    const std::string frag_src = read_text_file(frag_path);
    if (vert_src.empty() || frag_src.empty()) {
        return 0;
    }

    GLuint vs = compile_shader(GL_VERTEX_SHADER, vert_src, vert_path.c_str());
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, frag_src, frag_path.c_str());
    if (!vs || !fs) {
        if (vs) gl::DeleteShader(vs);
        if (fs) gl::DeleteShader(fs);
        return 0;
    }

    return link_program_stages(vs, fs);
}

std::uint32_t build_compute_program_from_file(const std::string& comp_path) {
    if (!gl::CreateShader || !gl::CreateProgram) {
        return 0;
    }

    const std::string comp_src = read_text_file(comp_path);
    if (comp_src.empty()) {
        return 0;
    }

    GLuint cs = compile_shader(GL_COMPUTE_SHADER, comp_src, comp_path.c_str());
    if (!cs) {
        return 0;
    }

    return link_program_stages(cs, 0);
}

}  // namespace irige::rhi
