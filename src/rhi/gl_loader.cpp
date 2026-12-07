#include "rhi/gl_loader.hpp"

#include <iostream>
#include <string_view>

namespace irige::rhi::gl {

GLenum (APIENTRY *GetError)() = nullptr;
void (APIENTRY *Viewport)(GLint, GLint, GLsizei, GLsizei) = nullptr;
void (APIENTRY *ClearColor)(GLfloat, GLfloat, GLfloat, GLfloat) = nullptr;
void (APIENTRY *Clear)(GLbitfield) = nullptr;
void (APIENTRY *Enable)(GLenum) = nullptr;
void (APIENTRY *Disable)(GLenum) = nullptr;
void (APIENTRY *DepthFunc)(GLenum) = nullptr;
void (APIENTRY *DepthMask)(GLboolean) = nullptr;
void (APIENTRY *CullFace)(GLenum) = nullptr;
void (APIENTRY *FrontFace)(GLenum) = nullptr;
void (APIENTRY *PolygonMode)(GLenum, GLenum) = nullptr;
void (APIENTRY *PolygonOffset)(GLfloat, GLfloat) = nullptr;
void (APIENTRY *ColorMask)(GLboolean, GLboolean, GLboolean, GLboolean) = nullptr;
const unsigned char* (APIENTRY *GetString)(GLenum) = nullptr;
const unsigned char* (APIENTRY *GetStringi)(GLenum, GLuint) = nullptr;
void (APIENTRY *GetIntegerv)(GLenum, GLint*) = nullptr;
void (APIENTRY *ReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*) = nullptr;

void (APIENTRY *CreateVertexArrays)(GLsizei, GLuint*) = nullptr;
void (APIENTRY *DeleteVertexArrays)(GLsizei, const GLuint*) = nullptr;
void (APIENTRY *BindVertexArray)(GLuint) = nullptr;
void (APIENTRY *CreateBuffers)(GLsizei, GLuint*) = nullptr;
void (APIENTRY *DeleteBuffers)(GLsizei, const GLuint*) = nullptr;
void (APIENTRY *BindBuffer)(GLenum, GLuint) = nullptr;
void (APIENTRY *BindBufferBase)(GLenum, GLuint, GLuint) = nullptr;
void (APIENTRY *BindBufferRange)(GLenum, GLuint, GLuint, GLintptr, GLsizeiptr) = nullptr;
void (APIENTRY *NamedBufferStorage)(GLuint, GLsizeiptr, const void*, GLbitfield) = nullptr;
void (APIENTRY *NamedBufferSubData)(GLuint, GLintptr, GLsizeiptr, const void*) = nullptr;
void (APIENTRY *GetNamedBufferSubData)(GLuint, GLintptr, GLsizeiptr, void*) = nullptr;
void (APIENTRY *VertexArrayVertexBuffer)(GLuint, GLuint, GLuint, GLsizeiptr, GLsizei) = nullptr;
void (APIENTRY *VertexArrayElementBuffer)(GLuint, GLuint) = nullptr;
void (APIENTRY *EnableVertexArrayAttrib)(GLuint, GLuint) = nullptr;
void (APIENTRY *VertexArrayAttribFormat)(GLuint, GLuint, GLint, GLenum, GLboolean, GLuint) = nullptr;
void (APIENTRY *VertexArrayAttribIFormat)(GLuint, GLuint, GLint, GLenum, GLuint) = nullptr;
void (APIENTRY *VertexArrayAttribBinding)(GLuint, GLuint, GLuint) = nullptr;

void (APIENTRY *CreateFramebuffers)(GLsizei, GLuint*) = nullptr;
void (APIENTRY *DeleteFramebuffers)(GLsizei, const GLuint*) = nullptr;
void (APIENTRY *BindFramebuffer)(GLenum, GLuint) = nullptr;
void (APIENTRY *NamedFramebufferTexture)(GLuint, GLenum, GLuint, GLint) = nullptr;
void (APIENTRY *NamedFramebufferTextureLayer)(GLuint, GLenum, GLuint, GLint, GLint) = nullptr;
void (APIENTRY *NamedFramebufferRenderbuffer)(GLuint, GLenum, GLenum, GLuint) = nullptr;
void (APIENTRY *NamedFramebufferDrawBuffer)(GLuint, GLenum) = nullptr;
void (APIENTRY *NamedFramebufferReadBuffer)(GLuint, GLenum) = nullptr;
GLenum (APIENTRY *CheckNamedFramebufferStatus)(GLuint, GLenum) = nullptr;
void (APIENTRY *CreateTextures)(GLenum, GLsizei, GLuint*) = nullptr;
void (APIENTRY *GenTextures)(GLsizei, GLuint*) = nullptr;
void (APIENTRY *DeleteTextures)(GLsizei, const GLuint*) = nullptr;
void (APIENTRY *BindTextureUnit)(GLuint, GLuint) = nullptr;
void (APIENTRY *TextureStorage2D)(GLuint, GLsizei, GLenum, GLsizei, GLsizei) = nullptr;
void (APIENTRY *TextureStorage3D)(GLuint, GLsizei, GLenum, GLsizei, GLsizei, GLsizei) = nullptr;
void (APIENTRY *TextureSubImage2D)(GLuint, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*) = nullptr;
void (APIENTRY *GenerateTextureMipmap)(GLuint) = nullptr;
void (APIENTRY *TextureParameteri)(GLuint, GLenum, GLint) = nullptr;
void (APIENTRY *TextureParameterfv)(GLuint, GLenum, const GLfloat*) = nullptr;
void (APIENTRY *GetTextureLevelParameteriv)(GLuint, GLint, GLenum, GLint*) = nullptr;
void (APIENTRY *TextureView)(GLuint, GLenum, GLuint, GLenum, GLuint, GLuint, GLuint, GLuint) = nullptr;
void (APIENTRY *CreateRenderbuffers)(GLsizei, GLuint*) = nullptr;
void (APIENTRY *DeleteRenderbuffers)(GLsizei, const GLuint*) = nullptr;
void (APIENTRY *NamedRenderbufferStorage)(GLuint, GLenum, GLsizei, GLsizei) = nullptr;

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
void (APIENTRY *ProgramUniformMatrix3fv)(GLuint, GLint, GLsizei, GLboolean, const GLfloat*) = nullptr;
void (APIENTRY *ProgramUniform4fv)(GLuint, GLint, GLsizei, const GLfloat*) = nullptr;
void (APIENTRY *ProgramUniform3fv)(GLuint, GLint, GLsizei, const GLfloat*) = nullptr;
void (APIENTRY *ProgramUniform1f)(GLuint, GLint, GLfloat) = nullptr;
void (APIENTRY *ProgramUniform1i)(GLuint, GLint, GLint) = nullptr;
void (APIENTRY *ProgramUniform1ui)(GLuint, GLint, GLuint) = nullptr;
void (APIENTRY *DrawArrays)(GLenum, GLint, GLsizei) = nullptr;
void (APIENTRY *DrawElements)(GLenum, GLsizei, GLenum, const void*) = nullptr;
void (APIENTRY *MultiDrawElementsIndirect)(GLenum, GLenum, const void*, GLsizei, GLsizei) = nullptr;
void (APIENTRY *DispatchCompute)(GLuint, GLuint, GLuint) = nullptr;
void (APIENTRY *MemoryBarrier)(GLbitfield) = nullptr;
GLsync (APIENTRY *FenceSync)(GLenum, GLbitfield) = nullptr;
GLenum (APIENTRY *ClientWaitSync)(GLsync, GLbitfield, GLuint64) = nullptr;
void (APIENTRY *DeleteSync)(GLsync) = nullptr;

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
    ok &= load_fn(loader, GetError, "glGetError");
    ok &= load_fn(loader, Viewport, "glViewport");
    ok &= load_fn(loader, ClearColor, "glClearColor");
    ok &= load_fn(loader, Clear, "glClear");
    ok &= load_fn(loader, Enable, "glEnable");
    ok &= load_fn(loader, Disable, "glDisable");
    ok &= load_fn(loader, DepthFunc, "glDepthFunc");
    ok &= load_fn(loader, DepthMask, "glDepthMask");
    ok &= load_fn(loader, CullFace, "glCullFace");
    ok &= load_fn(loader, FrontFace, "glFrontFace");
    ok &= load_fn(loader, PolygonMode, "glPolygonMode");
    ok &= load_fn(loader, PolygonOffset, "glPolygonOffset");
    ok &= load_fn(loader, ColorMask, "glColorMask");
    ok &= load_fn(loader, GetString, "glGetString");
    ok &= load_fn(loader, GetStringi, "glGetStringi");
    ok &= load_fn(loader, GetIntegerv, "glGetIntegerv");
    ok &= load_fn(loader, ReadPixels, "glReadPixels");

    ok &= load_fn(loader, CreateVertexArrays, "glCreateVertexArrays");
    ok &= load_fn(loader, DeleteVertexArrays, "glDeleteVertexArrays");
    ok &= load_fn(loader, BindVertexArray, "glBindVertexArray");
    ok &= load_fn(loader, CreateBuffers, "glCreateBuffers");
    ok &= load_fn(loader, DeleteBuffers, "glDeleteBuffers");
    ok &= load_fn(loader, BindBuffer, "glBindBuffer");
    ok &= load_fn(loader, BindBufferBase, "glBindBufferBase");
    ok &= load_fn(loader, BindBufferRange, "glBindBufferRange");
    ok &= load_fn(loader, NamedBufferStorage, "glNamedBufferStorage");
    ok &= load_fn(loader, NamedBufferSubData, "glNamedBufferSubData");
    ok &= load_fn(loader, GetNamedBufferSubData, "glGetNamedBufferSubData");
    ok &= load_fn(loader, VertexArrayVertexBuffer, "glVertexArrayVertexBuffer");
    ok &= load_fn(loader, VertexArrayElementBuffer, "glVertexArrayElementBuffer");
    ok &= load_fn(loader, EnableVertexArrayAttrib, "glEnableVertexArrayAttrib");
    ok &= load_fn(loader, VertexArrayAttribFormat, "glVertexArrayAttribFormat");
    ok &= load_fn(loader, VertexArrayAttribIFormat, "glVertexArrayAttribIFormat");
    ok &= load_fn(loader, VertexArrayAttribBinding, "glVertexArrayAttribBinding");

    ok &= load_fn(loader, CreateFramebuffers, "glCreateFramebuffers");
    ok &= load_fn(loader, DeleteFramebuffers, "glDeleteFramebuffers");
    ok &= load_fn(loader, BindFramebuffer, "glBindFramebuffer");
    ok &= load_fn(loader, NamedFramebufferTexture, "glNamedFramebufferTexture");
    ok &= load_fn(loader, NamedFramebufferTextureLayer, "glNamedFramebufferTextureLayer");
    ok &= load_fn(loader, NamedFramebufferRenderbuffer, "glNamedFramebufferRenderbuffer");
    ok &= load_fn(loader, NamedFramebufferDrawBuffer, "glNamedFramebufferDrawBuffer");
    ok &= load_fn(loader, NamedFramebufferReadBuffer, "glNamedFramebufferReadBuffer");
    ok &= load_fn(loader, CheckNamedFramebufferStatus, "glCheckNamedFramebufferStatus");
    ok &= load_fn(loader, CreateTextures, "glCreateTextures");
    ok &= load_fn(loader, GenTextures, "glGenTextures");
    ok &= load_fn(loader, DeleteTextures, "glDeleteTextures");
    ok &= load_fn(loader, BindTextureUnit, "glBindTextureUnit");
    ok &= load_fn(loader, TextureStorage2D, "glTextureStorage2D");
    ok &= load_fn(loader, TextureStorage3D, "glTextureStorage3D");
    ok &= load_fn(loader, TextureSubImage2D, "glTextureSubImage2D");
    ok &= load_fn(loader, GenerateTextureMipmap, "glGenerateTextureMipmap");
    ok &= load_fn(loader, TextureParameteri, "glTextureParameteri");
    ok &= load_fn(loader, TextureParameterfv, "glTextureParameterfv");
    ok &= load_fn(loader, GetTextureLevelParameteriv, "glGetTextureLevelParameteriv");
    ok &= load_fn(loader, TextureView, "glTextureView");
    ok &= load_fn(loader, CreateRenderbuffers, "glCreateRenderbuffers");
    ok &= load_fn(loader, DeleteRenderbuffers, "glDeleteRenderbuffers");
    ok &= load_fn(loader, NamedRenderbufferStorage, "glNamedRenderbufferStorage");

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
    ok &= load_fn(loader, ProgramUniformMatrix3fv, "glProgramUniformMatrix3fv");
    ok &= load_fn(loader, ProgramUniform4fv, "glProgramUniform4fv");
    ok &= load_fn(loader, ProgramUniform3fv, "glProgramUniform3fv");
    ok &= load_fn(loader, ProgramUniform1f, "glProgramUniform1f");
    ok &= load_fn(loader, ProgramUniform1i, "glProgramUniform1i");
    ok &= load_fn(loader, ProgramUniform1ui, "glProgramUniform1ui");
    ok &= load_fn(loader, DrawArrays, "glDrawArrays");
    ok &= load_fn(loader, DrawElements, "glDrawElements");
    ok &= load_fn(loader, MultiDrawElementsIndirect, "glMultiDrawElementsIndirect");
    ok &= load_fn(loader, DispatchCompute, "glDispatchCompute");
    ok &= load_fn(loader, MemoryBarrier, "glMemoryBarrier");
    ok &= load_fn(loader, FenceSync, "glFenceSync");
    ok &= load_fn(loader, ClientWaitSync, "glClientWaitSync");
    ok &= load_fn(loader, DeleteSync, "glDeleteSync");
    return ok;
}

bool has_gl_extension(const char* name) noexcept {
    if (!name || !*name || !GetIntegerv || !GetStringi) {
        return false;
    }
    GLint num_exts = 0;
    GetIntegerv(GL_NUM_EXTENSIONS, &num_exts);
    if (num_exts <= 0) {
        return false;
    }
    const std::string_view target(name);
    for (GLint i = 0; i < num_exts; ++i) {
        const unsigned char* ext_raw = GetStringi(GL_EXTENSIONS, static_cast<GLuint>(i));
        if (ext_raw && std::string_view(reinterpret_cast<const char*>(ext_raw)) == target) {
            return true;
        }
    }
    return false;
}

}  // namespace irige::rhi::gl
