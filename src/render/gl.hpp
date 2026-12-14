// The OpenGL 3.3 functions the renderer and the editor use, loaded through the caller's
// get-proc-address: no GL headers or loader library needed.
#pragma once

#include <cstdint>

namespace pp::gl
{

using GetProc = void *(*)(const char *name);

enum : unsigned
{
    TEXTURE_2D = 0x0DE1,
    RGBA8 = 0x8058,
    RGBA16F = 0x881A,
    RGBA = 0x1908,
    UNSIGNED_BYTE = 0x1401,
    UNSIGNED_SHORT = 0x1403,
    HALF_FLOAT = 0x140B,
    FLOAT = 0x1406,
    FRAMEBUFFER = 0x8D40,
    RENDERBUFFER = 0x8D41,
    COLOR_ATTACHMENT0 = 0x8CE0,
    DEPTH_ATTACHMENT = 0x8D00,
    DEPTH_COMPONENT24 = 0x81A6,
    COLOR_BUFFER_BIT = 0x4000,
    DEPTH_BUFFER_BIT = 0x0100,
    DEPTH_TEST = 0x0B71,
    CULL_FACE = 0x0B44,
    BLEND = 0x0BE2,
    ONE = 1,
    ONE_MINUS_SRC_ALPHA = 0x0303,
    ARRAY_BUFFER = 0x8892,
    STREAM_DRAW = 0x88E0,
    LINES = 0x0001,
    TRIANGLE_STRIP = 0x0005,
    TRIANGLES = 0x0004,
    VERTEX_SHADER = 0x8B31,
    FRAGMENT_SHADER = 0x8B30,
    COMPILE_STATUS = 0x8B81,
    LINK_STATUS = 0x8B82,
    TEXTURE0 = 0x84C0,
    TEXTURE1 = 0x84C1,
    TEXTURE2 = 0x84C2,
    TEXTURE_MIN_FILTER = 0x2801,
    TEXTURE_MAG_FILTER = 0x2800,
    TEXTURE_WRAP_S = 0x2802,
    TEXTURE_WRAP_T = 0x2803,
    LINEAR = 0x2601,
    CLAMP_TO_EDGE = 0x812F,
    FRAMEBUFFER_COMPLETE = 0x8CD5,
};

#define PP_GL_FUNCS(X)                                                                             \
    X(unsigned, CreateShader, unsigned)                                                            \
    X(void, ShaderSource, unsigned, int, const char *const *, const int *)                         \
    X(void, CompileShader, unsigned)                                                               \
    X(void, GetShaderiv, unsigned, unsigned, int *)                                                \
    X(void, GetShaderInfoLog, unsigned, int, int *, char *)                                        \
    X(unsigned, CreateProgram, void)                                                               \
    X(void, AttachShader, unsigned, unsigned)                                                      \
    X(void, LinkProgram, unsigned)                                                                 \
    X(void, GetProgramiv, unsigned, unsigned, int *)                                               \
    X(void, GetProgramInfoLog, unsigned, int, int *, char *)                                       \
    X(void, DeleteShader, unsigned)                                                                \
    X(void, DeleteProgram, unsigned)                                                               \
    X(void, UseProgram, unsigned)                                                                  \
    X(int, GetUniformLocation, unsigned, const char *)                                             \
    X(void, UniformMatrix4fv, int, int, unsigned char, const float *)                              \
    X(void, Uniform1f, int, float)                                                                 \
    X(void, Uniform1i, int, int)                                                                   \
    X(void, Uniform2f, int, float, float)                                                          \
    X(void, Uniform3f, int, float, float, float)                                                   \
    X(void, GenVertexArrays, int, unsigned *)                                                      \
    X(void, BindVertexArray, unsigned)                                                             \
    X(void, DeleteVertexArrays, int, const unsigned *)                                             \
    X(void, GenBuffers, int, unsigned *)                                                           \
    X(void, BindBuffer, unsigned, unsigned)                                                        \
    X(void, BufferData, unsigned, intptr_t, const void *, unsigned)                                \
    X(void, DeleteBuffers, int, const unsigned *)                                                  \
    X(void, EnableVertexAttribArray, unsigned)                                                     \
    X(void, VertexAttribPointer, unsigned, int, unsigned, unsigned char, int, const void *)        \
    X(void, VertexAttribIPointer, unsigned, int, unsigned, int, const void *)                      \
    X(void, VertexAttribDivisor, unsigned, unsigned)                                               \
    X(void, DrawArraysInstanced, unsigned, int, int, int)                                          \
    X(void, DrawArrays, unsigned, int, int)                                                        \
    X(void, GenTextures, int, unsigned *)                                                          \
    X(void, BindTexture, unsigned, unsigned)                                                       \
    X(void, ActiveTexture, unsigned)                                                               \
    X(void, TexImage2D, unsigned, int, int, int, int, int, unsigned, unsigned, const void *)       \
    X(void, TexParameteri, unsigned, unsigned, int)                                                \
    X(void, DeleteTextures, int, const unsigned *)                                                 \
    X(void, GenFramebuffers, int, unsigned *)                                                      \
    X(void, BindFramebuffer, unsigned, unsigned)                                                   \
    X(void, FramebufferTexture2D, unsigned, unsigned, unsigned, unsigned, int)                     \
    X(void, DeleteFramebuffers, int, const unsigned *)                                             \
    X(void, GenRenderbuffers, int, unsigned *)                                                     \
    X(void, BindRenderbuffer, unsigned, unsigned)                                                  \
    X(void, RenderbufferStorage, unsigned, unsigned, int, int)                                     \
    X(void, FramebufferRenderbuffer, unsigned, unsigned, unsigned, unsigned)                       \
    X(void, DeleteRenderbuffers, int, const unsigned *)                                            \
    X(void, Viewport, int, int, int, int)                                                          \
    X(void, ClearColor, float, float, float, float)                                                \
    X(void, Clear, unsigned)                                                                       \
    X(void, Enable, unsigned)                                                                      \
    X(void, Disable, unsigned)                                                                     \
    X(void, BlendFunc, unsigned, unsigned)                                                         \
    X(void, DepthMask, unsigned char)                                                              \
    X(void, ReadPixels, int, int, int, int, unsigned, unsigned, void *)                            \
    X(unsigned, CheckFramebufferStatus, unsigned)

struct Functions
{
#define PP_GL_MEMBER(ret, name, ...) ret (*name)(__VA_ARGS__) = nullptr;
    PP_GL_FUNCS(PP_GL_MEMBER)
#undef PP_GL_MEMBER
};

// Fills `f`; the name of the first function not found, or nullptr when all were.
inline const char *load(Functions &f, GetProc get)
{
#define PP_GL_LOAD(ret, name, ...)                                                                 \
    f.name = reinterpret_cast<ret (*)(__VA_ARGS__)>(get("gl" #name));                              \
    if (!f.name)                                                                                   \
    {                                                                                              \
        return "gl" #name;                                                                         \
    }
    PP_GL_FUNCS(PP_GL_LOAD)
#undef PP_GL_LOAD
    return nullptr;
}

} // namespace pp::gl
