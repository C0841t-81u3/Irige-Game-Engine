#include "rhi/gl_loader.hpp"

#include <iostream>

namespace irige::rhi::gl {

void (APIENTRY *Viewport)(GLint, GLint, GLsizei, GLsizei) = nullptr;
void (APIENTRY *ClearColor)(GLfloat, GLfloat, GLfloat, GLfloat) = nullptr;
void (APIENTRY *Clear)(GLbitfield) = nullptr;
void (APIENTRY *Enable)(GLenum) = nullptr;
void (APIENTRY *CullFace)(GLenum) = nullptr;
void (APIENTRY *FrontFace)(GLenum) = nullptr;
void (APIENTRY *PolygonMode)(GLenum, GLenum) = nullptr;
const unsigned char* (APIENTRY *GetString)(GLenum) = nullptr;

void (APIENTRY *CreateVertexArrays)(GLsizei, GLuint*) = nullptr;
void (APIENTRY *DeleteVertexArrays)(GLsizei, const GLuint*) = nullptr;
void (APIENTRY *BindVertexArray)(GLuint) = nullptr;
void (APIENTRY *CreateBuffers)(GLsizei, GLuint*) = nullptr;
void (APIENTRY *DeleteBuffers)(GLsizei, const GLuint*) = nullptr;
void (APIENTRY *NamedBufferStorage)(GLuint, GLsizeiptr, const void*, GLbitfield) = nullptr;
void (APIENTRY *VertexArrayVertexBuffer)(GLuint, GLuint, GLuint, GLsizeiptr, GLsizei) = nullptr;
void (APIENTRY *VertexArrayElementBuffer)(GLuint, GLuint) = nullptr;
void (APIENTRY *EnableVertexArrayAttrib)(GLuint, GLuint) = nullptr;
void (APIENTRY *VertexArrayAttribFormat)(GLuint, GLuint, GLint, GLenum, GLboolean, GLuint) = nullptr;
void (APIENTRY *VertexArrayAttribBinding)(GLuint, GLuint, GLuint) = nullptr;

GLuint (APIENTRY *CreateShader)(GLenum) = nullptr;
void (APIENTRY *ShaderSource)(GLuint, GLsizei, const GLchar* const*, const GLint*) = nullptr;
void (APIENTRY *CompileShader)(GLuint) = nullptr;
void (APIENTRY *GetShaderiv)(GLuint, GLenum, GLint*) = nullptr;
void (APIENTRY *GetShaderInfoLog)(GLuint, GLsizei, GLsizei*, GLchar*) = nullptr;
void (APIENTRY *DeleteShader)(GLuint) = nullptr;
GLuint (APIENTRY *CreateProgram)() = nullptr;
void (APIENTRY *AttachShader)(GLuint, GLuint) = nullptr;
void (APIENTRY *LinkProgram)(GLuint) = nullptr;
void (APIENTRY *GetProgramiv)(GLuint, GLenum, GLint*) = nullptr;
void (APIENTRY *GetProgramInfoLog)(GLuint, GLsizei, GLsizei*, GLchar*) = nullptr;
void (APIENTRY *UseProgram)(GLuint) = nullptr;
void (APIENTRY *DeleteProgram)(GLuint) = nullptr;
GLint (APIENTRY *GetUniformLocation)(GLuint, const GLchar*) = nullptr;
void (APIENTRY *ProgramUniformMatrix4fv)(GLuint, GLint, GLsizei, GLboolean, const GLfloat*) = nullptr;
void (APIENTRY *ProgramUniform3fv)(GLuint, GLint, GLsizei, const GLfloat*) = nullptr;
void (APIENTRY *ProgramUniform1f)(GLuint, GLint, GLfloat) = nullptr;
void (APIENTRY *DrawElements)(GLenum, GLsizei, GLenum, const void*) = nullptr;

namespace {

template <typename Fn>
bool load_fn(LoadProc loader, Fn& out_fn, const char* name) noexcept {
    if (!loader) {
        return false;
    }
    GenericProc addr = loader(name);
    if (!addr) {
        std::cerr << "[RHI/GL] Missing OpenGL 4.5 function: " << name << "\n";
        return false;
    }
    out_fn = reinterpret_cast<Fn>(addr);
    return true;
}

}  // namespace

bool load_gl45(LoadProc loader) noexcept {
    if (!loader) {
        return false;
    }

    bool ok = true;
    ok &= load_fn(loader, Viewport, "glViewport");
    ok &= load_fn(loader, ClearColor, "glClearColor");
    ok &= load_fn(loader, Clear, "glClear");
    ok &= load_fn(loader, Enable, "glEnable");
    ok &= load_fn(loader, CullFace, "glCullFace");
    ok &= load_fn(loader, FrontFace, "glFrontFace");
    ok &= load_fn(loader, PolygonMode, "glPolygonMode");
    ok &= load_fn(loader, GetString, "glGetString");

    ok &= load_fn(loader, CreateVertexArrays, "glCreateVertexArrays");
    ok &= load_fn(loader, DeleteVertexArrays, "glDeleteVertexArrays");
    ok &= load_fn(loader, BindVertexArray, "glBindVertexArray");
    ok &= load_fn(loader, CreateBuffers, "glCreateBuffers");
    ok &= load_fn(loader, DeleteBuffers, "glDeleteBuffers");
    ok &= load_fn(loader, NamedBufferStorage, "glNamedBufferStorage");
    ok &= load_fn(loader, VertexArrayVertexBuffer, "glVertexArrayVertexBuffer");
    ok &= load_fn(loader, VertexArrayElementBuffer, "glVertexArrayElementBuffer");
    ok &= load_fn(loader, EnableVertexArrayAttrib, "glEnableVertexArrayAttrib");
    ok &= load_fn(loader, VertexArrayAttribFormat, "glVertexArrayAttribFormat");
    ok &= load_fn(loader, VertexArrayAttribBinding, "glVertexArrayAttribBinding");

    ok &= load_fn(loader, CreateShader, "glCreateShader");
    ok &= load_fn(loader, ShaderSource, "glShaderSource");
    ok &= load_fn(loader, CompileShader, "glCompileShader");
    ok &= load_fn(loader, GetShaderiv, "glGetShaderiv");
    ok &= load_fn(loader, GetShaderInfoLog, "glGetShaderInfoLog");
    ok &= load_fn(loader, DeleteShader, "glDeleteShader");
    ok &= load_fn(loader, CreateProgram, "glCreateProgram");
    ok &= load_fn(loader, AttachShader, "glAttachShader");
    ok &= load_fn(loader, LinkProgram, "glLinkProgram");
    ok &= load_fn(loader, GetProgramiv, "glGetProgramiv");
    ok &= load_fn(loader, GetProgramInfoLog, "glGetProgramInfoLog");
    ok &= load_fn(loader, UseProgram, "glUseProgram");
    ok &= load_fn(loader, DeleteProgram, "glDeleteProgram");
    ok &= load_fn(loader, GetUniformLocation, "glGetUniformLocation");
    ok &= load_fn(loader, ProgramUniformMatrix4fv, "glProgramUniformMatrix4fv");
    ok &= load_fn(loader, ProgramUniform3fv, "glProgramUniform3fv");
    ok &= load_fn(loader, ProgramUniform1f, "glProgramUniform1f");
    ok &= load_fn(loader, DrawElements, "glDrawElements");
    return ok;
}

}  // namespace irige::rhi::gl
