#pragma once
// OpenGL ES 3.0 entry points of the renderer (SACRED_GLES builds, platform/renderer_gl.cpp). They are looked up
// through SDL_GL_GetProcAddress once a context exists instead of being linked: SDL opens the GLES and EGL libraries
// itself, and on handhelds their names and locations differ from one firmware to the next (vendor blobs, glvnd,
// Mesa). The pointers carry the names of the functions, so the renderer's code is the same for both builds.
#define GL_GLES_PROTOTYPES 0
#include <GLES3/gl3.h>
#include <SDL.h>
#include <string>

namespace sacred::gles {
#define SACRED_GLES_FUNCTIONS(X)                                                                                       \
    X(ActiveTexture, ACTIVETEXTURE)                                                                                    \
    X(AttachShader, ATTACHSHADER)                                                                                      \
    X(BindBuffer, BINDBUFFER)                                                                                          \
    X(BindFramebuffer, BINDFRAMEBUFFER)                                                                                \
    X(BindRenderbuffer, BINDRENDERBUFFER)                                                                              \
    X(BindSampler, BINDSAMPLER)                                                                                        \
    X(BindTexture, BINDTEXTURE)                                                                                        \
    X(BindVertexArray, BINDVERTEXARRAY)                                                                                \
    X(BlendFunc, BLENDFUNC)                                                                                            \
    X(BlitFramebuffer, BLITFRAMEBUFFER)                                                                                \
    X(BufferData, BUFFERDATA)                                                                                          \
    X(BufferSubData, BUFFERSUBDATA)                                                                                    \
    X(CheckFramebufferStatus, CHECKFRAMEBUFFERSTATUS)                                                                  \
    X(Clear, CLEAR)                                                                                                    \
    X(ClearColor, CLEARCOLOR)                                                                                          \
    X(ClearDepthf, CLEARDEPTHF)                                                                                        \
    X(ClearStencil, CLEARSTENCIL)                                                                                      \
    X(ColorMask, COLORMASK)                                                                                            \
    X(CompileShader, COMPILESHADER)                                                                                    \
    X(CreateProgram, CREATEPROGRAM)                                                                                    \
    X(CreateShader, CREATESHADER)                                                                                      \
    X(CullFace, CULLFACE)                                                                                              \
    X(DeleteBuffers, DELETEBUFFERS)                                                                                    \
    X(DeleteFramebuffers, DELETEFRAMEBUFFERS)                                                                          \
    X(DeleteProgram, DELETEPROGRAM)                                                                                    \
    X(DeleteRenderbuffers, DELETERENDERBUFFERS)                                                                        \
    X(DeleteSamplers, DELETESAMPLERS)                                                                                  \
    X(DeleteShader, DELETESHADER)                                                                                      \
    X(DeleteTextures, DELETETEXTURES)                                                                                  \
    X(DeleteVertexArrays, DELETEVERTEXARRAYS)                                                                          \
    X(DepthFunc, DEPTHFUNC)                                                                                            \
    X(DepthMask, DEPTHMASK)                                                                                            \
    X(DepthRangef, DEPTHRANGEF)                                                                                        \
    X(Disable, DISABLE)                                                                                                \
    X(DrawArrays, DRAWARRAYS)                                                                                          \
    X(DrawElements, DRAWELEMENTS)                                                                                      \
    X(Enable, ENABLE)                                                                                                  \
    X(EnableVertexAttribArray, ENABLEVERTEXATTRIBARRAY)                                                                \
    X(Flush, FLUSH)                                                                                                    \
    X(FramebufferRenderbuffer, FRAMEBUFFERRENDERBUFFER)                                                                \
    X(FramebufferTexture2D, FRAMEBUFFERTEXTURE2D)                                                                      \
    X(FrontFace, FRONTFACE)                                                                                            \
    X(GenBuffers, GENBUFFERS)                                                                                          \
    X(GenFramebuffers, GENFRAMEBUFFERS)                                                                                \
    X(GenRenderbuffers, GENRENDERBUFFERS)                                                                              \
    X(GenSamplers, GENSAMPLERS)                                                                                        \
    X(GenTextures, GENTEXTURES)                                                                                        \
    X(GenVertexArrays, GENVERTEXARRAYS)                                                                                \
    X(GenerateMipmap, GENERATEMIPMAP)                                                                                  \
    X(GetError, GETERROR)                                                                                              \
    X(GetIntegerv, GETINTEGERV)                                                                                        \
    X(GetProgramInfoLog, GETPROGRAMINFOLOG)                                                                            \
    X(GetProgramiv, GETPROGRAMIV)                                                                                      \
    X(GetRenderbufferParameteriv, GETRENDERBUFFERPARAMETERIV)                                                          \
    X(GetShaderInfoLog, GETSHADERINFOLOG)                                                                              \
    X(GetShaderiv, GETSHADERIV)                                                                                        \
    X(GetString, GETSTRING)                                                                                            \
    X(GetStringi, GETSTRINGI)                                                                                          \
    X(GetUniformLocation, GETUNIFORMLOCATION)                                                                          \
    X(LinkProgram, LINKPROGRAM)                                                                                        \
    X(PixelStorei, PIXELSTOREI)                                                                                        \
    X(ReadBuffer, READBUFFER)                                                                                          \
    X(ReadPixels, READPIXELS)                                                                                          \
    X(RenderbufferStorage, RENDERBUFFERSTORAGE)                                                                        \
    X(SamplerParameteri, SAMPLERPARAMETERI)                                                                            \
    X(Scissor, SCISSOR)                                                                                                \
    X(ShaderSource, SHADERSOURCE)                                                                                      \
    X(StencilFunc, STENCILFUNC)                                                                                        \
    X(StencilMask, STENCILMASK)                                                                                        \
    X(StencilOp, STENCILOP)                                                                                            \
    X(TexImage2D, TEXIMAGE2D)                                                                                          \
    X(TexParameteri, TEXPARAMETERI)                                                                                    \
    X(TexSubImage2D, TEXSUBIMAGE2D)                                                                                    \
    X(Uniform1f, UNIFORM1F)                                                                                            \
    X(Uniform1i, UNIFORM1I)                                                                                            \
    X(Uniform2f, UNIFORM2F)                                                                                            \
    X(Uniform2i, UNIFORM2I)                                                                                            \
    X(Uniform2iv, UNIFORM2IV)                                                                                          \
    X(Uniform3f, UNIFORM3F)                                                                                            \
    X(Uniform3fv, UNIFORM3FV)                                                                                          \
    X(Uniform4f, UNIFORM4F)                                                                                            \
    X(Uniform4fv, UNIFORM4FV)                                                                                          \
    X(Uniform4i, UNIFORM4I)                                                                                            \
    X(UniformMatrix4fv, UNIFORMMATRIX4FV)                                                                              \
    X(UseProgram, USEPROGRAM)                                                                                          \
    X(VertexAttrib2fv, VERTEXATTRIB2FV)                                                                                \
    X(VertexAttrib4fv, VERTEXATTRIB4FV)                                                                                \
    X(VertexAttribPointer, VERTEXATTRIBPOINTER)                                                                        \
    X(Viewport, VIEWPORT)

#define SACRED_GLES_POINTER(name, upper) inline PFNGL##upper##PROC gl##name = nullptr;
SACRED_GLES_FUNCTIONS(SACRED_GLES_POINTER)
#undef SACRED_GLES_POINTER

// ES 3.2 (or OES/EXT_draw_elements_base_vertex); null when the context has neither, and then the renderer points
// the vertex arrays at the base vertex itself.
using DrawElementsBaseVertex = void(GL_APIENTRYP)(GLenum mode, GLsizei count, GLenum type, const void* indices,
                                                  GLint basevertex);
inline DrawElementsBaseVertex draw_elements_base_vertex = nullptr;

// Looks every function up in the current context. Returns the name of the first one missing, or an empty string.
inline std::string load() {
#define SACRED_GLES_LOAD(name, upper)                                                                                  \
    gl##name = reinterpret_cast<PFNGL##upper##PROC>(SDL_GL_GetProcAddress("gl" #name));                                \
    if (!gl##name) {                                                                                                   \
        return "gl" #name;                                                                                             \
    }
    SACRED_GLES_FUNCTIONS(SACRED_GLES_LOAD)
#undef SACRED_GLES_LOAD
    return {};
}
}

namespace sacred {
using namespace sacred::gles;
}
