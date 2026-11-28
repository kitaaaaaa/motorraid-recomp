/* Minimal OpenGL 4.3 core loader for Windows: only what the renderer uses. */
#ifndef GLLOAD_H
#define GLLOAD_H
#include <windows.h>
#include <GL/gl.h>
#include <stddef.h>
#include <stdint.h>

typedef char GLchar;
typedef ptrdiff_t GLsizeiptr;
typedef ptrdiff_t GLintptr;

#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER 0x8B31
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_SHADER_STORAGE_BUFFER 0x90D2
#define GL_DYNAMIC_DRAW 0x88E8
#define GL_TEXTURE0 0x84C0
#define GL_R8UI 0x8232
#define GL_R16UI 0x8234
#define GL_RED_INTEGER 0x8D94
#define GL_FRAMEBUFFER_SRGB 0x8DB9

#define GLFUNCS(X) \
    X(GLuint, glCreateShader, (GLenum t)) \
    X(void, glShaderSource, (GLuint s, GLsizei n, const GLchar *const *src, const GLint *len)) \
    X(void, glCompileShader, (GLuint s)) \
    X(void, glGetShaderiv, (GLuint s, GLenum p, GLint *v)) \
    X(void, glGetShaderInfoLog, (GLuint s, GLsizei n, GLsizei *len, GLchar *log)) \
    X(void, glDeleteShader, (GLuint s)) \
    X(GLuint, glCreateProgram, (void)) \
    X(void, glAttachShader, (GLuint p, GLuint s)) \
    X(void, glLinkProgram, (GLuint p)) \
    X(void, glGetProgramiv, (GLuint p, GLenum e, GLint *v)) \
    X(void, glGetProgramInfoLog, (GLuint p, GLsizei n, GLsizei *len, GLchar *log)) \
    X(void, glUseProgram, (GLuint p)) \
    X(GLint, glGetUniformLocation, (GLuint p, const GLchar *name)) \
    X(void, glUniform1i, (GLint l, GLint v)) \
    X(void, glUniform2f, (GLint l, GLfloat a, GLfloat b)) \
    X(void, glGenBuffers, (GLsizei n, GLuint *b)) \
    X(void, glBindBuffer, (GLenum t, GLuint b)) \
    X(void, glBufferData, (GLenum t, GLsizeiptr n, const void *d, GLenum u)) \
    X(void, glBufferSubData, (GLenum t, GLintptr o, GLsizeiptr n, const void *d)) \
    X(void, glBindBufferBase, (GLenum t, GLuint i, GLuint b)) \
    X(void, glGenVertexArrays, (GLsizei n, GLuint *a)) \
    X(void, glBindVertexArray, (GLuint a)) \
    X(void, glActiveTexture, (GLenum t))

#define GLDECL(ret, name, args) typedef ret (APIENTRY *PFN_##name) args; extern PFN_##name name;
GLFUNCS(GLDECL)
#undef GLDECL

/* Creates a 4.3 core context on the window's DC. Returns 0 on failure (message on stderr). */
int gl_create_context(HWND hwnd, HDC *dc_out, HGLRC *rc_out);
void gl_swap_interval(int n);

#endif
