#pragma once

#include <cstddef>
#include <cstdint>

#if defined(_WIN32)
#  ifndef APIENTRY
#    define APIENTRY __stdcall
#  endif
#else
#  ifndef APIENTRY
#    define APIENTRY
#  endif
#endif

// Minimal OpenGL 4.5 Core + DSA declarations (zero external loader generator needed)
using GLenum     = unsigned int;
using GLboolean  = unsigned char;
using GLbitfield = unsigned int;
using GLint      = int;
using GLuint     = unsigned int;
using GLsizei    = int;
using GLfloat    = float;
using GLchar     = char;
using GLsizeiptr = std::ptrdiff_t;

inline constexpr GLenum GL_FALSE               = 0;
inline constexpr GLenum GL_TRUE                = 1;
inline constexpr GLenum GL_TRIANGLES           = 0x0004;
inline constexpr GLenum GL_DEPTH_TEST          = 0x0B71;
inline constexpr GLenum GL_CULL_FACE           = 0x0B44;
inline constexpr GLenum GL_BACK                = 0x0405;
inline constexpr GLenum GL_CCW                 = 0x0901;
inline constexpr GLenum GL_FRONT_AND_BACK      = 0x0408;
inline constexpr GLenum GL_LINE                = 0x1B01;
inline constexpr GLenum GL_FILL                = 0x1B02;
inline constexpr GLenum GL_UNSIGNED_INT        = 0x1405;
inline constexpr GLenum GL_FLOAT               = 0x1406;
inline constexpr GLenum GL_COLOR_BUFFER_BIT    = 0x00004000;
inline constexpr GLenum GL_DEPTH_BUFFER_BIT    = 0x00000100;
inline constexpr GLenum GL_FRAGMENT_SHADER     = 0x8B30;
inline constexpr GLenum GL_VERTEX_SHADER       = 0x8B31;
inline constexpr GLenum GL_COMPILE_STATUS      = 0x8B81;
inline constexpr GLenum GL_LINK_STATUS         = 0x8B82;
inline constexpr GLenum GL_VENDOR              = 0x1F00;
inline constexpr GLenum GL_RENDERER            = 0x1F01;
inline constexpr GLenum GL_VERSION             = 0x1F02;
inline constexpr GLenum GL_FRAMEBUFFER_SRGB    = 0x8DB9;

namespace irige::rhi::gl {

using GenericProc = void (*)();
using LoadProc = GenericProc (*)(const char* name);

// Function pointers loaded once at context creation
extern void (APIENTRY *Viewport)(GLint x, GLint y, GLsizei width, GLsizei height);
extern void (APIENTRY *ClearColor)(GLfloat r, GLfloat g, GLfloat b, GLfloat a);
extern void (APIENTRY *Clear)(GLbitfield mask);
extern void (APIENTRY *Enable)(GLenum cap);
extern void (APIENTRY *CullFace)(GLenum mode);
extern void (APIENTRY *FrontFace)(GLenum mode);
extern void (APIENTRY *PolygonMode)(GLenum face, GLenum mode);
extern const unsigned char* (APIENTRY *GetString)(GLenum name);

// OpenGL 4.5 Direct State Access (DSA)
extern void (APIENTRY *CreateVertexArrays)(GLsizei n, GLuint* arrays);
extern void (APIENTRY *DeleteVertexArrays)(GLsizei n, const GLuint* arrays);
extern void (APIENTRY *BindVertexArray)(GLuint array);
extern void (APIENTRY *CreateBuffers)(GLsizei n, GLuint* buffers);
extern void (APIENTRY *DeleteBuffers)(GLsizei n, const GLuint* buffers);
extern void (APIENTRY *NamedBufferStorage)(GLuint buffer, GLsizeiptr size, const void* data, GLbitfield flags);
extern void (APIENTRY *VertexArrayVertexBuffer)(GLuint vaobj, GLuint bindingindex, GLuint buffer, GLsizeiptr offset, GLsizei stride);
extern void (APIENTRY *VertexArrayElementBuffer)(GLuint vaobj, GLuint buffer);
extern void (APIENTRY *EnableVertexArrayAttrib)(GLuint vaobj, GLuint index);
extern void (APIENTRY *VertexArrayAttribFormat)(GLuint vaobj, GLuint attribindex, GLint size, GLenum type, GLboolean normalized, GLuint relativeoffset);
extern void (APIENTRY *VertexArrayAttribBinding)(GLuint vaobj, GLuint attribindex, GLuint bindingindex);

// Shaders & Programs
extern GLuint (APIENTRY *CreateShader)(GLenum type);
extern void (APIENTRY *ShaderSource)(GLuint shader, GLsizei count, const GLchar* const* string, const GLint* length);
extern void (APIENTRY *CompileShader)(GLuint shader);
extern void (APIENTRY *GetShaderiv)(GLuint shader, GLenum pname, GLint* params);
extern void (APIENTRY *GetShaderInfoLog)(GLuint shader, GLsizei bufSize, GLsizei* length, GLchar* infoLog);
extern void (APIENTRY *DeleteShader)(GLuint shader);
extern GLuint (APIENTRY *CreateProgram)();
extern void (APIENTRY *AttachShader)(GLuint program, GLuint shader);
extern void (APIENTRY *LinkProgram)(GLuint program);
extern void (APIENTRY *GetProgramiv)(GLuint program, GLenum pname, GLint* params);
extern void (APIENTRY *GetProgramInfoLog)(GLuint program, GLsizei bufSize, GLsizei* length, GLchar* infoLog);
extern void (APIENTRY *UseProgram)(GLuint program);
extern void (APIENTRY *DeleteProgram)(GLuint program);
extern GLint (APIENTRY *GetUniformLocation)(GLuint program, const GLchar* name);
extern void (APIENTRY *ProgramUniformMatrix4fv)(GLuint program, GLint location, GLsizei count, GLboolean transpose, const GLfloat* value);
extern void (APIENTRY *ProgramUniform3fv)(GLuint program, GLint location, GLsizei count, const GLfloat* value);
extern void (APIENTRY *ProgramUniform1f)(GLuint program, GLint location, GLfloat v0);
extern void (APIENTRY *DrawElements)(GLenum mode, GLsizei count, GLenum type, const void* indices);

bool load_gl45(LoadProc loader) noexcept;

}  // namespace irige::rhi::gl
