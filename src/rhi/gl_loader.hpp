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
using GLintptr   = std::ptrdiff_t;
using GLsizeiptr = std::ptrdiff_t;
using GLuint64   = std::uint64_t;
using GLsync     = struct __GLsync*;

inline constexpr GLenum GL_NO_ERROR                  = 0;
inline constexpr GLenum GL_NONE                      = 0;
inline constexpr GLenum GL_FALSE                     = 0;
inline constexpr GLenum GL_TRUE                      = 1;
inline constexpr GLenum GL_TRIANGLES                 = 0x0004;
inline constexpr GLenum GL_LESS                      = 0x0201;
inline constexpr GLenum GL_LEQUAL                    = 0x0203;
inline constexpr GLenum GL_DEPTH_TEST                = 0x0B71;
inline constexpr GLenum GL_CULL_FACE                 = 0x0B44;
inline constexpr GLenum GL_BLEND                     = 0x0BE2;
inline constexpr GLenum GL_SCISSOR_TEST              = 0x0C11;
inline constexpr GLenum GL_POLYGON_OFFSET_FILL       = 0x8037;
inline constexpr GLenum GL_BACK                      = 0x0405;
inline constexpr GLenum GL_CCW                       = 0x0901;
inline constexpr GLenum GL_FRONT_AND_BACK            = 0x0408;
inline constexpr GLenum GL_LINE                      = 0x1B01;
inline constexpr GLenum GL_FILL                      = 0x1B02;
inline constexpr GLenum GL_UNSIGNED_BYTE             = 0x1401;
inline constexpr GLenum GL_UNSIGNED_INT              = 0x1405;
inline constexpr GLenum GL_FLOAT                     = 0x1406;
inline constexpr GLenum GL_HALF_FLOAT                = 0x140B;
inline constexpr GLenum GL_RGBA                      = 0x1908;
inline constexpr GLenum GL_RG                        = 0x8227;
inline constexpr GLenum GL_TEXTURE_2D                = 0x0DE1;
inline constexpr GLenum GL_TEXTURE_2D_ARRAY          = 0x8C1A;
inline constexpr GLenum GL_TEXTURE_BORDER_COLOR      = 0x1004;
inline constexpr GLenum GL_TEXTURE_MAG_FILTER        = 0x2800;
inline constexpr GLenum GL_TEXTURE_MIN_FILTER        = 0x2801;
inline constexpr GLenum GL_TEXTURE_WRAP_S            = 0x2802;
inline constexpr GLenum GL_TEXTURE_WRAP_T            = 0x2803;
inline constexpr GLenum GL_TEXTURE_COMPARE_MODE      = 0x884C;
inline constexpr GLenum GL_TEXTURE_COMPARE_FUNC      = 0x884D;
inline constexpr GLenum GL_COMPARE_REF_TO_TEXTURE    = 0x884E;
inline constexpr GLenum GL_NEAREST                   = 0x2600;
inline constexpr GLenum GL_LINEAR                    = 0x2601;
inline constexpr GLenum GL_LINEAR_MIPMAP_LINEAR      = 0x2703;
inline constexpr GLenum GL_REPEAT                    = 0x2901;
inline constexpr GLenum GL_MIRRORED_REPEAT           = 0x8370;
inline constexpr GLenum GL_CLAMP_TO_BORDER           = 0x812D;
inline constexpr GLenum GL_CLAMP_TO_EDGE             = 0x812F;
inline constexpr GLenum GL_RGBA8                     = 0x8058;
inline constexpr GLenum GL_SRGB8_ALPHA8              = 0x8C43;
inline constexpr GLenum GL_RG16F                     = 0x822F;
inline constexpr GLenum GL_DEPTH_COMPONENT24         = 0x81A6;
inline constexpr GLenum GL_DEPTH24_STENCIL8          = 0x88F0;
inline constexpr GLenum GL_COLOR_BUFFER_BIT          = 0x00004000;
inline constexpr GLenum GL_DEPTH_BUFFER_BIT          = 0x00000100;
inline constexpr GLenum GL_FRAGMENT_SHADER           = 0x8B30;
inline constexpr GLenum GL_VERTEX_SHADER             = 0x8B31;
inline constexpr GLenum GL_COMPUTE_SHADER            = 0x91B9;
inline constexpr GLenum GL_COMPILE_STATUS            = 0x8B81;
inline constexpr GLenum GL_LINK_STATUS               = 0x8B82;
inline constexpr GLenum GL_VENDOR                    = 0x1F00;
inline constexpr GLenum GL_RENDERER                  = 0x1F01;
inline constexpr GLenum GL_VERSION                   = 0x1F02;
inline constexpr GLenum GL_EXTENSIONS                = 0x1F03;
inline constexpr GLenum GL_NUM_EXTENSIONS            = 0x821D;
inline constexpr GLenum GL_TEXTURE_BASE_LEVEL        = 0x813C;
inline constexpr GLenum GL_TEXTURE_MAX_LEVEL         = 0x813D;
inline constexpr GLenum GL_TEXTURE_COMPRESSED_IMAGE_SIZE = 0x86A0;
inline constexpr GLenum GL_TEXTURE_COMPRESSED        = 0x86A1;
inline constexpr GLenum GL_COMPRESSED_RGBA_S3TC_DXT5_EXT       = 0x83F3;
inline constexpr GLenum GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT = 0x8C4F;
inline constexpr GLenum GL_COMPRESSED_RGBA_BPTC_UNORM          = 0x8E8C;
inline constexpr GLenum GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM    = 0x8E8D;
inline constexpr GLenum GL_FRAMEBUFFER_SRGB          = 0x8DB9;
inline constexpr GLenum GL_FRAMEBUFFER               = 0x8D40;
inline constexpr GLenum GL_RENDERBUFFER              = 0x8D41;
inline constexpr GLenum GL_COLOR_ATTACHMENT0         = 0x8CE0;
inline constexpr GLenum GL_DEPTH_ATTACHMENT          = 0x8D00;
inline constexpr GLenum GL_DEPTH_STENCIL_ATTACHMENT  = 0x821A;
inline constexpr GLenum GL_FRAMEBUFFER_COMPLETE      = 0x8CD5;
inline constexpr GLbitfield GL_DYNAMIC_STORAGE_BIT   = 0x0100;
inline constexpr GLenum GL_SHADER_STORAGE_BUFFER     = 0x90D2;
inline constexpr GLenum GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT = 0x90DF;
inline constexpr GLenum GL_DRAW_INDIRECT_BUFFER      = 0x8F3F;
inline constexpr GLbitfield GL_COMMAND_BARRIER_BIT       = 0x00000040u;
inline constexpr GLbitfield GL_BUFFER_UPDATE_BARRIER_BIT = 0x00000200u;
inline constexpr GLbitfield GL_SHADER_STORAGE_BARRIER_BIT = 0x00002000u;
inline constexpr GLenum GL_SYNC_GPU_COMMANDS_COMPLETE = 0x9117;
inline constexpr GLenum GL_ALREADY_SIGNALED          = 0x911A;
inline constexpr GLenum GL_TIMEOUT_EXPIRED           = 0x911B;
inline constexpr GLenum GL_CONDITION_SATISFIED       = 0x911C;
inline constexpr GLbitfield GL_SYNC_FLUSH_COMMANDS_BIT = 0x00000001u;

namespace irige::rhi::gl {

using GenericProc = void (*)();
using LoadProc = GenericProc (*)(const char* name);

// Function pointers loaded once at context creation
extern GLenum (APIENTRY *GetError)();
extern void (APIENTRY *Viewport)(GLint x, GLint y, GLsizei width, GLsizei height);
extern void (APIENTRY *ClearColor)(GLfloat r, GLfloat g, GLfloat b, GLfloat a);
extern void (APIENTRY *Clear)(GLbitfield mask);
extern void (APIENTRY *Enable)(GLenum cap);
extern void (APIENTRY *Disable)(GLenum cap);
extern void (APIENTRY *DepthFunc)(GLenum func);
extern void (APIENTRY *DepthMask)(GLboolean flag);
extern void (APIENTRY *CullFace)(GLenum mode);
extern void (APIENTRY *FrontFace)(GLenum mode);
extern void (APIENTRY *PolygonMode)(GLenum face, GLenum mode);
extern void (APIENTRY *PolygonOffset)(GLfloat factor, GLfloat units);
extern void (APIENTRY *ColorMask)(GLboolean red, GLboolean green, GLboolean blue, GLboolean alpha);
extern const unsigned char* (APIENTRY *GetString)(GLenum name);
extern const unsigned char* (APIENTRY *GetStringi)(GLenum name, GLuint index);
extern void (APIENTRY *GetIntegerv)(GLenum pname, GLint* data);
extern void (APIENTRY *ReadPixels)(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, void* pixels);

// OpenGL 4.5 Direct State Access (DSA) - Buffers & VAOs
extern void (APIENTRY *CreateVertexArrays)(GLsizei n, GLuint* arrays);
extern void (APIENTRY *DeleteVertexArrays)(GLsizei n, const GLuint* arrays);
extern void (APIENTRY *BindVertexArray)(GLuint array);
extern void (APIENTRY *CreateBuffers)(GLsizei n, GLuint* buffers);
extern void (APIENTRY *DeleteBuffers)(GLsizei n, const GLuint* buffers);
extern void (APIENTRY *BindBuffer)(GLenum target, GLuint buffer);
extern void (APIENTRY *BindBufferBase)(GLenum target, GLuint index, GLuint buffer);
extern void (APIENTRY *BindBufferRange)(GLenum target, GLuint index, GLuint buffer, GLintptr offset, GLsizeiptr size);
extern void (APIENTRY *NamedBufferStorage)(GLuint buffer, GLsizeiptr size, const void* data, GLbitfield flags);
extern void (APIENTRY *NamedBufferSubData)(GLuint buffer, GLintptr offset, GLsizeiptr size, const void* data);
extern void (APIENTRY *GetNamedBufferSubData)(GLuint buffer, GLintptr offset, GLsizeiptr size, void* data);
extern void (APIENTRY *VertexArrayVertexBuffer)(GLuint vaobj, GLuint bindingindex, GLuint buffer, GLsizeiptr offset, GLsizei stride);
extern void (APIENTRY *VertexArrayElementBuffer)(GLuint vaobj, GLuint buffer);
extern void (APIENTRY *EnableVertexArrayAttrib)(GLuint vaobj, GLuint index);
extern void (APIENTRY *VertexArrayAttribFormat)(GLuint vaobj, GLuint attribindex, GLint size, GLenum type, GLboolean normalized, GLuint relativeoffset);
extern void (APIENTRY *VertexArrayAttribIFormat)(GLuint vaobj, GLuint attribindex, GLint size, GLenum type, GLuint relativeoffset);
extern void (APIENTRY *VertexArrayAttribBinding)(GLuint vaobj, GLuint attribindex, GLuint bindingindex);

// OpenGL 4.5 Direct State Access (DSA) - Framebuffers, Textures, Renderbuffers
extern void (APIENTRY *CreateFramebuffers)(GLsizei n, GLuint* framebuffers);
extern void (APIENTRY *DeleteFramebuffers)(GLsizei n, const GLuint* framebuffers);
extern void (APIENTRY *BindFramebuffer)(GLenum target, GLuint framebuffer);
extern void (APIENTRY *NamedFramebufferTexture)(GLuint framebuffer, GLenum attachment, GLuint texture, GLint level);
extern void (APIENTRY *NamedFramebufferTextureLayer)(GLuint framebuffer, GLenum attachment, GLuint texture, GLint level, GLint layer);
extern void (APIENTRY *NamedFramebufferRenderbuffer)(GLuint framebuffer, GLenum attachment, GLenum renderbuffertarget, GLuint renderbuffer);
extern void (APIENTRY *NamedFramebufferDrawBuffer)(GLuint framebuffer, GLenum buf);
extern void (APIENTRY *NamedFramebufferReadBuffer)(GLuint framebuffer, GLenum mode);
extern GLenum (APIENTRY *CheckNamedFramebufferStatus)(GLuint framebuffer, GLenum target);
extern void (APIENTRY *CreateTextures)(GLenum target, GLsizei n, GLuint* textures);
extern void (APIENTRY *GenTextures)(GLsizei n, GLuint* textures);
extern void (APIENTRY *DeleteTextures)(GLsizei n, const GLuint* textures);
extern void (APIENTRY *BindTextureUnit)(GLuint unit, GLuint texture);
extern void (APIENTRY *TextureStorage2D)(GLuint texture, GLsizei levels, GLenum internalformat, GLsizei width, GLsizei height);
extern void (APIENTRY *TextureStorage3D)(GLuint texture, GLsizei levels, GLenum internalformat, GLsizei width, GLsizei height, GLsizei depth);
extern void (APIENTRY *TextureSubImage2D)(GLuint texture, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const void* pixels);
extern void (APIENTRY *GenerateTextureMipmap)(GLuint texture);
extern void (APIENTRY *TextureParameteri)(GLuint texture, GLenum pname, GLint param);
extern void (APIENTRY *TextureParameterfv)(GLuint texture, GLenum pname, const GLfloat* params);
extern void (APIENTRY *GetTextureLevelParameteriv)(GLuint texture, GLint level, GLenum pname, GLint* params);
extern void (APIENTRY *TextureView)(GLuint texture, GLenum target, GLuint origtexture, GLenum internalformat, GLuint minlevel, GLuint numlevels, GLuint minlayer, GLuint numlayers);
extern void (APIENTRY *CreateRenderbuffers)(GLsizei n, GLuint* renderbuffers);
extern void (APIENTRY *DeleteRenderbuffers)(GLsizei n, const GLuint* renderbuffers);
extern void (APIENTRY *NamedRenderbufferStorage)(GLuint renderbuffer, GLenum internalformat, GLsizei width, GLsizei height);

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
extern void (APIENTRY *ProgramUniformMatrix3fv)(GLuint program, GLint location, GLsizei count, GLboolean transpose, const GLfloat* value);
extern void (APIENTRY *ProgramUniform4fv)(GLuint program, GLint location, GLsizei count, const GLfloat* value);
extern void (APIENTRY *ProgramUniform3fv)(GLuint program, GLint location, GLsizei count, const GLfloat* value);
extern void (APIENTRY *ProgramUniform1f)(GLuint program, GLint location, GLfloat v0);
extern void (APIENTRY *ProgramUniform1i)(GLuint program, GLint location, GLint v0);
extern void (APIENTRY *ProgramUniform1ui)(GLuint program, GLint location, GLuint v0);
extern void (APIENTRY *DrawArrays)(GLenum mode, GLint first, GLsizei count);
extern void (APIENTRY *DrawElements)(GLenum mode, GLsizei count, GLenum type, const void* indices);
extern void (APIENTRY *MultiDrawElementsIndirect)(GLenum mode, GLenum type, const void* indirect, GLsizei drawcount, GLsizei stride);
extern void (APIENTRY *DispatchCompute)(GLuint num_groups_x, GLuint num_groups_y, GLuint num_groups_z);
extern void (APIENTRY *MemoryBarrier)(GLbitfield barriers);
extern GLsync (APIENTRY *FenceSync)(GLenum condition, GLbitfield flags);
extern GLenum (APIENTRY *ClientWaitSync)(GLsync sync, GLbitfield flags, GLuint64 timeout);
extern void (APIENTRY *DeleteSync)(GLsync sync);

bool load_gl45(LoadProc loader) noexcept;
[[nodiscard]] bool has_gl_extension(const char* name) noexcept;

}  // namespace irige::rhi::gl
