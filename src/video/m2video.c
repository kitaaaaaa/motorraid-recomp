/* Model 2 video in OpenGL: the System 24 tilemap layer, drawn per pixel on the GPU.
 * Adapted from the Operation Moongate port's native Model 2 renderer (moon/src/moon_native.cpp),
 * rewired from the PS2 port's tile block to the arcade's tile RAM layout. Behaviour follows
 * MAME's segaic24 draw_common/draw_rect and model2 screen_update. 3D polygons are not drawn yet. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "glload.h"
#include "m2video.h"

/* Tile RAM (u16 words): names 0x0000-0x3fff (4 layers x 64x64), line scroll 0x4000 (0x200 per
 * layer), scroll registers 0x5000 (h) / 0x5004 (v), window masks 0x6000 (layers 0,1) and 0x6800
 * (layers 2,3), 4 words per line, one bit per 8 pixels. */
static const char *kVs =
    "#version 430\n"
    "void main() { vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2); gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }\n";

static const char *kTileFs =
    "#version 430\n"
    "out vec4 oColor;\n"
    "layout(std430, binding = 4) readonly buffer Tiles { uint tw[]; };\n"
    "uniform usampler2D uSheet, uPal, uXlat;\n"
    "uniform vec2 uScale;\n"
    "uniform int uHigh, uGamma;\n"
    "const uint NONE = 0xffffffffu;\n"
    "uint rd16(int i) { uint w = tw[i >> 1]; return (i & 1) != 0 ? (w >> 16u) : (w & 0xffffu); }\n"
    "uint tilePixel(int L, int sx, int sy, uint tpri, bool opaque)\n"
    "{\n"
    "    uint name = rd16(L * 0x1000 + ((sy >> 3) & 63) * 64 + ((sx >> 3) & 63));\n"
    "    uint c = name & 0x3fffu;\n"
    "    uint pen = texelFetch(uSheet, ivec2(int(c >> 7u) * 8 + (sx & 7), int(c & 127u) * 8 + (sy & 7)), 0).r;\n"
    "    if (!opaque && (pen == 0u || (name >> 15u) != tpri)) return NONE;\n"
    "    return ((name >> 7u) & 0xffu) * 16u + pen;\n"
    "}\n"
    "uint layerPixel(int L, int x, int y, uint tpri, bool opaque)\n"
    "{\n"
    "    uint hscr = rd16(0x5000 + L), vscr = rd16(0x5004 + L), ctrl = rd16(0x5004 + (L & 2));\n"
    "    if ((vscr & 0x8000u) != 0u) return NONE;\n"
    "    if ((ctrl & 0x6000u) != 0u) {\n"
    "        if ((L & 1) != 0) return NONE;\n"
    "        uint mode = (ctrl & 0x6000u) >> 13u;\n"
    "        int vs = int(vscr & 0x1ffu);\n"
    "        uint hv = ((hscr & 0x8000u) != 0u) ? rd16(0x4000 + 0x200 * L + y) : hscr;\n"
    "        int h = int(hv & 0x1ffu);\n"
    "        int l = L;\n"
    "        if (mode == 1u) {\n"
    "            uint nv = (0u - vscr) & 0x1ffu;\n"
    "            if (((0u - vscr) & 0x200u) == 0u) l ^= 1;\n"
    "            if (uint(y) >= nv) l ^= 1;\n"
    "        } else {\n"
    "            if ((hv & 0x200u) == 0u) l ^= 1;\n"
    "            if (x >= h) l ^= 1;\n"
    "        }\n"
    "        return tilePixel(l, (x - h) & 511, (y + vs) & 511, tpri, opaque);\n"
    "    }\n"
    "    int sx;\n"
    "    if ((hscr & 0x8000u) != 0u) sx = int((0u - rd16(0x4000 + 0x200 * L + y)) & 0x1ffu);\n"
    "    else sx = int((0u - hscr) & 0x1ffu);\n"
    "    int sy = int(vscr & 0x1ffu) + y;\n"
    "    uint m = rd16((L >= 2 ? 0x6800 : 0x6000) + y * 4 + (x >> 7));\n"
    "    if ((L & 1) != 0) m = ~m & 0xffffu;\n"
    "    if ((m & (0x8000u >> uint((x & 127) >> 3))) != 0u) return NONE;\n"
    "    return tilePixel(L, (x + sx) & 511, sy & 511, tpri, opaque);\n"
    "}\n"
    "uint xl(int ch, uint c) { return texelFetch(uXlat, ivec2(0x40, ch * 32 + int((c >> uint(ch * 5)) & 31u)), 0).r & 0xffu; }\n"
    "void main()\n"
    "{\n"
    "    ivec2 p = ivec2(gl_FragCoord.x / uScale.x, 383.0 - gl_FragCoord.y / uScale.y);\n"
    "    if (p.x < 0 || p.x >= 496 || p.y < 0 || p.y >= 384) discard;\n"
    "    uint v = 0u;\n"
    "    if (uHigh == 0) {\n"
    "        for (int L = 3; L >= 2; --L) { uint r = layerPixel(L, p.x, p.y, 0u, true); if (r != NONE) v = r; }\n"
    "        for (int L = 1; L >= 0; --L) { uint r = layerPixel(L, p.x, p.y, 0u, false); if (r != NONE) v = r; }\n"
    "    } else {\n"
    "        for (int L = 3; L >= 0; --L) { uint r = layerPixel(L, p.x, p.y, 1u, false); if (r != NONE) v = r; }\n"
    "        if (v == 0u) discard;\n"
    "    }\n"
    "    uint pal = texelFetch(uPal, ivec2(int(v), 0), 0).r;\n"
    "    vec3 c = vec3(xl(0, pal), xl(1, pal), xl(2, pal));\n"
    "    if (uGamma != 0) c = floor(max((c - 64.0) * 255.0 / 191.0, 0.0));\n"
    "    oColor = vec4(c / 255.0, 1.0);\n"
    "}\n";

static struct {
    GLuint prog, vao, tiles, sheet, pal, xlat;
    GLint uSheet, uPal, uXlat, uScale, uHigh, uGamma;
    uint8_t *lin;            /* 1024 x 1024 pens, tile c at ((c >> 7) * 8, (c & 127) * 8) */
    uint8_t *last_char;      /* char RAM as last decoded */
    int gamma;
} V;

static GLuint compile(GLenum type, const char *src)
{
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetShaderInfoLog(s, sizeof log, NULL, log);
        fprintf(stderr, "video: shader error: %s\n", log);
        return 0;
    }
    return s;
}

static GLuint utex(GLenum internal, int w, int h)
{
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, (GLint)internal, w, h, 0, GL_RED_INTEGER,
                 internal == GL_R8UI ? GL_UNSIGNED_BYTE : GL_UNSIGNED_SHORT, NULL);
    return t;
}

int m2video_init(int gamma)
{
    GLuint vs = compile(GL_VERTEX_SHADER, kVs), fs = compile(GL_FRAGMENT_SHADER, kTileFs);
    if (!vs || !fs) return 0;
    V.prog = glCreateProgram();
    glAttachShader(V.prog, vs);
    glAttachShader(V.prog, fs);
    glLinkProgram(V.prog);
    GLint ok = 0;
    glGetProgramiv(V.prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetProgramInfoLog(V.prog, sizeof log, NULL, log);
        fprintf(stderr, "video: link error: %s\n", log);
        return 0;
    }
    V.uSheet = glGetUniformLocation(V.prog, "uSheet");
    V.uPal = glGetUniformLocation(V.prog, "uPal");
    V.uXlat = glGetUniformLocation(V.prog, "uXlat");
    V.uScale = glGetUniformLocation(V.prog, "uScale");
    V.uHigh = glGetUniformLocation(V.prog, "uHigh");
    V.uGamma = glGetUniformLocation(V.prog, "uGamma");
    glGenVertexArrays(1, &V.vao);
    glGenBuffers(1, &V.tiles);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, V.tiles);
    glBufferData(GL_SHADER_STORAGE_BUFFER, 0x10000, NULL, GL_DYNAMIC_DRAW);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    V.sheet = utex(GL_R8UI, 1024, 1024);
    V.pal = utex(GL_R16UI, 0x2000, 1);
    V.xlat = utex(GL_R16UI, 256, 96);
    V.lin = calloc(1, 1024 * 1024);
    V.last_char = calloc(1, 0x80000);
    V.gamma = gamma;
    return 1;
}

/* char RAM: 8x8 tiles, 4 bits per pixel, 32 bytes per tile, pixels MSB-first within each u16 */
static void decode_chars(const uint8_t *chr)
{
    const uint16_t *w = (const uint16_t *)chr;
    for (int c = 0; c < 0x4000; c++) {
        if (!memcmp(chr + c * 32, V.last_char + c * 32, 32)) continue;
        memcpy(V.last_char + c * 32, chr + c * 32, 32);
        int ox = (c >> 7) * 8, oy = (c & 127) * 8;
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++)
                V.lin[(oy + y) * 1024 + ox + x] = (uint8_t)((w[c * 16 + y * 2 + (x >> 2)] >> (12 - 4 * (x & 3))) & 15);
    }
}

void m2video_frame(const M2Video *in, int win_w, int win_h)
{
    decode_chars(in->char_ram);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, V.tiles);
    glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, 0x10000, in->tile_ram);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, V.sheet);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1024, 1024, GL_RED_INTEGER, GL_UNSIGNED_BYTE, V.lin);
    glActiveTexture(GL_TEXTURE0 + 1);
    glBindTexture(GL_TEXTURE_2D, V.pal);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0x2000, 1, GL_RED_INTEGER, GL_UNSIGNED_SHORT, in->palette);
    glActiveTexture(GL_TEXTURE0 + 2);
    glBindTexture(GL_TEXTURE_2D, V.xlat);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 96, GL_RED_INTEGER, GL_UNSIGNED_SHORT, in->colorxlat);

    glViewport(0, 0, win_w, win_h);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(V.prog);
    glBindVertexArray(V.vao);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, V.tiles);
    glUniform1i(V.uSheet, 0);
    glUniform1i(V.uPal, 1);
    glUniform1i(V.uXlat, 2);
    glUniform2f(V.uScale, (float)win_w / 496.0f, (float)win_h / 384.0f);
    glUniform1i(V.uGamma, V.gamma);
    /* low-priority tiles, (polygons go here), then high-priority tiles */
    glUniform1i(V.uHigh, 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glUniform1i(V.uHigh, 1);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}
