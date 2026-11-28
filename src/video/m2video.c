/* Model 2 video in OpenGL.
 * Tilemap: the System 24 layer per pixel on the GPU, adapted from the Operation Moongate port's
 * native Model 2 renderer (moon/src/moon_native.cpp) and rewired to the arcade's tile RAM layout;
 * behaviour follows MAME's segaic24 draw_common/draw_rect and model2 screen_update.
 * Polygons: projection, order and viewport as MAME's model2_v.cpp; texel fetch, bilinear filter,
 * mip levels, microtexture, translucency, luma and colour lookup as MAME's model2rd.ipp.
 * Everything is drawn at the native 496x384, then scaled to the window. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "glload.h"
#include "m2video.h"

static const char *kVs =
    "#version 430\n"
    "void main() { vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2); gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }\n";

/* Tile RAM (u16 words): names 0x0000-0x3fff (4 layers x 64x64), line scroll 0x4000 (0x200 per
 * layer), scroll registers 0x5000 (h) / 0x5004 (v), window masks 0x6000 (layers 0,1) and 0x6800
 * (layers 2,3), 4 words per line, one bit per 8 pixels. */
static const char *kTileFs =
    "#version 430\n"
    "out vec4 oColor;\n"
    "layout(std430, binding = 4) readonly buffer Tiles { uint tw[]; };\n"
    "uniform usampler2D uSheet, uPal, uXlat;\n"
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
    "    ivec2 p = ivec2(gl_FragCoord.x, 383.0 - gl_FragCoord.y);\n"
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

/* Polygon info, 3 ivec4 per polygon: {th0|th1<<16, th2|th3<<16, luma, texlod},
 * {center x, center y, 0, 0}, {viewport min x, max x, min y, max y} in screen pixels. */
static const char *kPolyVs =
    "#version 430\n"
    "layout(location = 0) in vec3 aPos;\n"
    "layout(location = 1) in vec2 aUv;\n"
    "layout(location = 2) in float aPoly;\n"
    "uniform vec2 uCrtc;\n"
    "layout(std430, binding = 5) readonly buffer Polys { ivec4 P[]; };\n"
    "out vec2 vUv;\n"
    "flat out int vPoly;\n"
    "void main()\n"
    "{\n"
    "    int i = int(aPoly);\n"
    "    ivec4 c = P[i * 3 + 1];\n"
    "    float z = aPos.z + 1.17549435e-38;\n"
    "    float sx = uCrtc.x + float(c.x) + aPos.x / z;\n"
    "    float sy = (384.0 - float(c.y)) + uCrtc.y - aPos.y / z;\n"
    "    gl_Position = vec4((sx / 496.0 * 2.0 - 1.0) * aPos.z, (1.0 - sy / 384.0 * 2.0) * aPos.z, 0.0, aPos.z);\n"
    "    vUv = aUv;\n"
    "    vPoly = i;\n"
    "}\n";

static const char *kPolyFs =
    "#version 430\n"
    "in vec2 vUv;\n"
    "flat in int vPoly;\n"
    "out vec4 oColor;\n"
    "layout(std430, binding = 5) readonly buffer Polys { ivec4 P[]; };\n"
    "layout(std430, binding = 6) readonly buffer Tex0 { uint T0[]; };\n"
    "layout(std430, binding = 7) readonly buffer Tex1 { uint T1[]; };\n"
    "layout(std430, binding = 8) readonly buffer Luma { uint LU[]; };\n"
    "uniform usampler2D uPal, uXlat;\n"
    "uniform int uGamma;\n"
    "uniform int uLog2[128];\n"
    "int texw, texh, texx, texy, wrapx, wrapy, mirx, miry, sheet0, utexminlod, utexx, utexy;\n"
    "uint sheetWord(int s, uint i) { return s == 0 ? T0[i] : T1[i]; }\n"
    "uint texel(uint bx, uint by, uint x, uint y, int s)\n"
    "{\n"
    "    uint x2 = bx + x, y2 = by + y;\n"
    "    if (x2 >= 1024u) { x2 -= 1024u; y2 ^= 1024u; }\n"
    "    uint off = (y2 / 2u) * 512u + x2 / 2u;\n"
    "    uint t = sheetWord(s, (off >> 1) & 0x7ffffu);\n"
    "    if ((off & 1u) != 0u) t >>= 16;\n"
    "    if ((y & 1u) == 0u) t >>= 8;\n"
    "    if ((x & 1u) == 0u) t >>= 4;\n"
    "    return t & 15u;\n"
    "}\n"
    "uint LERP(uint x, uint y, uint a) { return (x + (((y - x) * a) >> 8)) & 0x00ff00ffu; }\n"
    "uint fetch(bool tr, int level, int u, int v)\n"
    "{\n"
    "    uint tw, th, tx, ty; int s;\n"
    "    if (level == -1) { tw = 128u; th = 128u; tx = uint(utexx); ty = uint(utexy); s = sheet0 ^ 1;\n"
    "        u <<= (1 << utexminlod); v <<= (1 << utexminlod); }\n"
    "    else { tw = uint(texw) >> level; th = uint(texh) >> level;\n"
    "        tx = ((uint(texx) - 2048u) >> level) & 2047u; ty = ((uint(texy) - 1024u) >> level) & 1023u;\n"
    "        s = ((level & 1) == 0) ? sheet0 : (sheet0 ^ 1); u >>= level; v >>= level; }\n"
    "    if (mirx != 0 && (uint(u) & (tw << 8)) != 0u) u = ~u;\n"
    "    if (miry != 0 && (uint(v) & (th << 8)) != 0u) v = ~v;\n"
    "    u -= 0x80; v -= 0x80;\n"
    "    uint uf = uint(u) & 0xffu, vf = uint(v) & 0xffu;\n"
    "    uint u0 = uint(u >> 8) & (tw - 1u), u1 = (u0 + 1u) & (tw - 1u);\n"
    "    uint v0 = uint(v >> 8) & (th - 1u), v1 = (v0 + 1u) & (th - 1u);\n"
    "    if (wrapx == 0 && u1 == 0u) { if (uf >= 0x80u) { u0 = u1; u1++; uf = 0u; } else { u1 = u0; u0--; uf = 0x100u; } }\n"
    "    if (wrapy == 0 && v1 == 0u) { if (vf >= 0x80u) { v0 = 0u; v1++; vf = 0u; } else { v1 = v0; v0--; vf = 0x100u; } }\n"
    "    uint t00 = texel(tx, ty, u0, v0, s) << 4, t01 = texel(tx, ty, u1, v0, s) << 4;\n"
    "    uint t10 = texel(tx, ty, u0, v1, s) << 4, t11 = texel(tx, ty, u1, v1, s) << 4;\n"
    "    if (tr) {\n"
    "        if (t00 != 0xf0u) t00 |= 0x00800000u; if (t01 != 0xf0u) t01 |= 0x00800000u;\n"
    "        if (t10 != 0xf0u) t10 |= 0x00800000u; if (t11 != 0xf0u) t11 |= 0x00800000u;\n"
    "        if (t00 == 0xf0u) t00 = t01 & 0xffu; if (t01 == 0xf0u) t01 = t00 & 0xffu;\n"
    "        if (t10 == 0xf0u) t10 = t11 & 0xffu; if (t11 == 0xf0u) t11 = t10 & 0xffu;\n"
    "    }\n"
    "    uint t0x = LERP(t00, t01, uf), t1x = LERP(t10, t11, uf);\n"
    "    if (tr) { if (t0x == 0xf0u) t0x = t1x & 0xffu; if (t1x == 0xf0u) t1x = t0x & 0xffu; }\n"
    "    return LERP(t0x, t1x, vf);\n"
    "}\n"
    "int fastLog2(float v)\n"
    "{\n"
    "    if (v < 0.0) return 0;\n"
    "    uint iv = floatBitsToUint(v) >> 16;\n"
    "    int e = int(iv >> 7) - 127;\n"
    "    return (e << 8) | uLog2[iv & 127u];\n"
    "}\n"
    "uint xl(int ch, uint c, uint luma) { return texelFetch(uXlat, ivec2(int(luma), ch * 32 + int((c >> uint(ch * 5)) & 31u)), 0).r & 0xffu; }\n"
    "void main()\n"
    "{\n"
    "    ivec4 h = P[vPoly * 3], vp = P[vPoly * 3 + 2];\n"
    "    ivec2 px = ivec2(gl_FragCoord.x, 383.0 - gl_FragCoord.y);\n"
    "    if (px.x < vp.x || px.x > vp.y || px.y < vp.z || px.y > vp.w) discard;\n"
    "    uint th0 = uint(h.x) & 0xffffu, th1 = uint(h.x) >> 16, th2 = uint(h.y) & 0xffffu, th3 = uint(h.y) >> 16;\n"
    "    uint renderer = (th0 >> 13) & 3u;\n"
    "    if (((th0 >> 15) & 1u) != 0u && ((px.x ^ px.y) & 1) == 0) discard;\n"
    "    uint colorbase = (th3 >> 6) & 0x3ffu;\n"
    "    uint objluma = uint(h.z) & 0xffu;\n"
    "    uint col = texelFetch(uPal, ivec2(int(colorbase) + 0x1000, 0), 0).r;\n"
    "    uint luma;\n"
    "    if ((renderer & 2u) == 0u) {\n"
    "        if (renderer == 1u) discard;\n"
    "        luma = objluma >> 2;\n"
    "    } else {\n"
    "        bool tr = (renderer & 1u) != 0u;\n"
    "        mirx = int((th0 >> 8) & 1u); miry = int((th0 >> 9) & 1u);\n"
    "        wrapx = int((th0 >> 6) & 1u) & (mirx ^ 1); wrapy = int((th0 >> 7) & 1u) & (miry ^ 1);\n"
    "        sheet0 = ((th2 & 0x1000u) != 0u) ? 1 : 0;\n"
    "        texw = 32 << int(th0 & 7u); texh = 32 << int((th0 >> 3) & 7u);\n"
    "        texx = 32 * int(th2 & 0x3fu); texy = 32 * int((th2 >> 6) & 0x1fu);\n"
    "        bool utex = ((th0 >> 12) & 1u) != 0u;\n"
    "        utexminlod = int((th0 >> 10) & 3u);\n"
    "        utexx = int((th2 >> 13) & 1u) * 128; utexy = int((th2 >> 14) & 3u) * 128;\n"
    "        int maxLevel = findMSB(min(texw, texh)) - 1;\n"
    "        float z = 1.0 / gl_FragCoord.w;\n"
    "        int mml = -h.w + fastLog2(z);\n"
    "        int level = clamp(mml >> 7, 0, maxLevel);\n"
    "        int u = int(vUv.x * 256.0), v = int(vUv.y * 256.0);\n"
    "        uint t = fetch(tr, level, u, v);\n"
    "        if (mml > 0 && level < maxLevel) t = LERP(t, fetch(tr, level + 1, u, v), uint((mml & 127) << 1));\n"
    "        else if (utex && mml < 0) t = LERP(t, fetch(tr, -1, u, v), uint(min((-mml) >> utexminlod, 127)));\n"
    "        if (tr) { if (t < 0x00400000u) discard; t &= 0xffu; }\n"
    "        uint lb = ((th1 & 0xffu) << 7) + (t >> 1);\n"
    "        uint lv = (LU[(lb >> 2) & 0x1fffu] >> ((lb & 3u) * 8u)) & 0xffu;\n"
    "        luma = min((lv * objluma / 256u) & 0xffu, 0x3fu);\n"
    "        col &= 0x7fffu;\n"
    "    }\n"
    "    vec3 c = vec3(xl(0, col, luma), xl(1, col, luma), xl(2, col, luma));\n"
    "    if (uGamma != 0) c = floor(max((c - 64.0) * 255.0 / 191.0, 0.0));\n"
    "    oColor = vec4(c / 255.0, 1.0);\n"
    "}\n";

static const int kLog2Table[128] = {
      0,   2,   5,   8,  11,  14,  16,  19,  22,  25,  27,  30,  33,  35,  38,  40,
     43,  46,  48,  51,  53,  56,  58,  61,  63,  65,  68,  70,  73,  75,  77,  80,
     82,  84,  87,  89,  91,  93,  96,  98, 100, 102, 104, 106, 109, 111, 113, 115,
    117, 119, 121, 123, 125, 127, 129, 132, 134, 136, 138, 140, 141, 143, 145, 147,
    149, 151, 153, 155, 157, 159, 161, 162, 164, 166, 168, 170, 172, 173, 175, 177,
    179, 181, 182, 184, 186, 188, 189, 191, 193, 194, 196, 198, 200, 201, 203, 205,
    206, 208, 209, 211, 213, 214, 216, 218, 219, 221, 222, 224, 225, 227, 229, 230,
    232, 233, 235, 236, 238, 239, 241, 242, 244, 245, 247, 248, 250, 251, 253, 254 };

static struct {
    GLuint prog, vao, tiles, sheet, pal, xlat;
    GLint uSheet, uPal, uXlat, uHigh, uGamma;
    GLuint polyProg, polyVao, polyVbo, polyInfo, tex0, tex1, luma, fbo, fboTex;
    GLint pPal, pXlat, pGamma, pLog2, pCrtc;
    float *verts; size_t vcap;
    int32_t *info; size_t icap;
    int *order; size_t ocap;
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

static GLuint link(const char *vsrc, const char *fsrc)
{
    GLuint vs = compile(GL_VERTEX_SHADER, vsrc), fs = compile(GL_FRAGMENT_SHADER, fsrc);
    if (!vs || !fs) return 0;
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetProgramInfoLog(p, sizeof log, NULL, log);
        fprintf(stderr, "video: link error: %s\n", log);
        return 0;
    }
    return p;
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

static GLuint ssbo(size_t bytes)
{
    GLuint b;
    glGenBuffers(1, &b);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, b);
    glBufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)bytes, NULL, GL_DYNAMIC_DRAW);
    return b;
}

int m2video_init(int gamma)
{
    V.prog = link(kVs, kTileFs);
    V.polyProg = link(kPolyVs, kPolyFs);
    if (!V.prog || !V.polyProg) return 0;
    V.uSheet = glGetUniformLocation(V.prog, "uSheet");
    V.uPal = glGetUniformLocation(V.prog, "uPal");
    V.uXlat = glGetUniformLocation(V.prog, "uXlat");
    V.uHigh = glGetUniformLocation(V.prog, "uHigh");
    V.uGamma = glGetUniformLocation(V.prog, "uGamma");
    V.pPal = glGetUniformLocation(V.polyProg, "uPal");
    V.pXlat = glGetUniformLocation(V.polyProg, "uXlat");
    V.pGamma = glGetUniformLocation(V.polyProg, "uGamma");
    V.pLog2 = glGetUniformLocation(V.polyProg, "uLog2");
    V.pCrtc = glGetUniformLocation(V.polyProg, "uCrtc");
    glGenVertexArrays(1, &V.vao);
    V.tiles = ssbo(0x10000);
    V.tex0 = ssbo(0x200000);
    V.tex1 = ssbo(0x200000);
    V.luma = ssbo(0x8000);
    glGenBuffers(1, &V.polyInfo);
    glGenVertexArrays(1, &V.polyVao);
    glGenBuffers(1, &V.polyVbo);
    glBindVertexArray(V.polyVao);
    glBindBuffer(GL_ARRAY_BUFFER, V.polyVbo);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (const void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (const void *)(3 * sizeof(float)));
    glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (const void *)(5 * sizeof(float)));
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glBindVertexArray(0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    V.sheet = utex(GL_R8UI, 1024, 1024);
    V.pal = utex(GL_R16UI, 0x2000, 1);
    V.xlat = utex(GL_R16UI, 256, 96);
    /* native-resolution frame */
    glGenTextures(1, &V.fboTex);
    glBindTexture(GL_TEXTURE_2D, V.fboTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 496, 384, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glGenFramebuffers(1, &V.fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, V.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, V.fboTex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { fprintf(stderr, "video: framebuffer incomplete\n"); return 0; }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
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

static void *grow(void *p, size_t *cap, size_t need, size_t elem)
{
    if (need <= *cap) return p;
    size_t n = *cap ? *cap : 4096;
    while (n < need) n *= 2;
    *cap = n;
    return realloc(p, n * elem);
}

static const M2Frame *sort_frame;
/* draw order = the reverse of MAME's render_polygons order (window high->low, z low->high, newest first) */
static int draw_cmp(const void *a, const void *b)
{
    const M2Poly *p = &sort_frame->polys[*(const int *)a], *q = &sort_frame->polys[*(const int *)b];
    if (p->window != q->window) return p->window < q->window ? -1 : 1;
    if (p->zsort != q->zsort) return p->zsort > q->zsort ? -1 : 1;
    return *(const int *)a < *(const int *)b ? -1 : 1;
}

static int build_polygons(const M2Video *in)
{
    const M2Frame *f = in->frame;
    if (!f || f->count == 0) return 0;
    V.order = grow(V.order, &V.ocap, (size_t)f->count, sizeof(int));
    for (int i = 0; i < f->count; i++) V.order[i] = i;
    sort_frame = f;
    qsort(V.order, (size_t)f->count, sizeof(int), draw_cmp);
    V.info = grow(V.info, &V.icap, (size_t)f->count * 12, sizeof(int32_t));
    V.verts = grow(V.verts, &V.vcap, (size_t)f->count * 6 * 3 * 6, sizeof(float));
    size_t nv = 0;
    for (int k = 0; k < f->count; k++) {
        const M2Poly *p = &f->polys[V.order[k]];
        int32_t *I = &V.info[k * 12];
        I[0] = p->th[0] | (p->th[1] << 16);
        I[1] = p->th[2] | (p->th[3] << 16);
        I[2] = p->luma;
        I[3] = p->texlod;
        I[4] = p->center[0]; I[5] = p->center[1]; I[6] = 0; I[7] = 0;
        /* MAME: rectangle(vp0 + xoffs, vp2 + xoffs, 384 - vp3 + yoffs, 384 - vp1 + yoffs), clipped to the screen */
        int x0 = p->viewport[0] + in->crtc_x, x1 = p->viewport[2] + in->crtc_x;
        int y0 = 384 - p->viewport[3] + in->crtc_y, y1 = 384 - p->viewport[1] + in->crtc_y;
        I[8] = x0 < 0 ? 0 : x0; I[9] = x1 > 495 ? 495 : x1; I[10] = y0 < 0 ? 0 : y0; I[11] = y1 > 383 ? 383 : y1;
        for (int t = 1; t + 1 < p->n; t++) {
            int idx[3] = { 0, t, t + 1 };
            for (int j = 0; j < 3; j++) {
                float *o = &V.verts[nv * 6];
                int i = idx[j];
                o[0] = p->x[i]; o[1] = p->y[i]; o[2] = p->z[i];
                o[3] = p->u[i] * 0.125f; o[4] = p->v[i] * 0.125f;
                o[5] = (float)k;
                nv++;
            }
        }
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, V.polyInfo);
    glBufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)((size_t)f->count * 12 * sizeof(int32_t)), V.info, GL_STREAM_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, V.polyVbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(nv * 6 * sizeof(float)), V.verts, GL_STREAM_DRAW);
    return (int)nv;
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

    glBindFramebuffer(GL_FRAMEBUFFER, V.fbo);
    glViewport(0, 0, 496, 384);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);

    /* low-priority tiles (with the background colour) */
    glUseProgram(V.prog);
    glBindVertexArray(V.vao);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, V.tiles);
    glUniform1i(V.uSheet, 0);
    glUniform1i(V.uPal, 1);
    glUniform1i(V.uXlat, 2);
    glUniform1i(V.uGamma, V.gamma);
    glUniform1i(V.uHigh, 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    /* polygons */
    int nv = build_polygons(in);
    if (nv > 0) {
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, V.tex0);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, 0x200000, in->texram0);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, V.tex1);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, 0x200000, in->texram1);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, V.luma);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, 0x8000, in->lumaram);
        glUseProgram(V.polyProg);
        glBindVertexArray(V.polyVao);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, V.polyInfo);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 6, V.tex0);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 7, V.tex1);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 8, V.luma);
        glUniform1i(V.pPal, 1);
        glUniform1i(V.pXlat, 2);
        glUniform1i(V.pGamma, V.gamma);
        glUniform1iv(V.pLog2, 128, kLog2Table);
        glUniform2f(V.pCrtc, (float)in->crtc_x, (float)in->crtc_y);
        glDrawArrays(GL_TRIANGLES, 0, nv);
    }

    /* high-priority tiles */
    glUseProgram(V.prog);
    glBindVertexArray(V.vao);
    glUniform1i(V.uHigh, 1);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    /* scale to the window */
    glBindFramebuffer(GL_READ_FRAMEBUFFER, V.fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glViewport(0, 0, win_w, win_h);
    glBlitFramebuffer(0, 0, 496, 384, 0, 0, win_w, win_h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}
