/* Model 2 video in OpenGL.
 * Tilemap: the System 24 layer per pixel on the GPU, adapted from the Operation Moongate port's
 * native Model 2 renderer (moon/src/moon_native.cpp) and rewired to the arcade's tile RAM layout;
 * behaviour follows MAME's segaic24 draw_common/draw_rect and model2 screen_update.
 * Polygons: projection, order and viewport as MAME's model2_v.cpp; texel fetch, bilinear filter,
 * mip levels, microtexture, translucency, luma and colour lookup as MAME's model2rd.ipp, except the deepest
 * mip level: MAME goes down to 2x2, but the game never stores a level past 5 (measured on a race frame's
 * texture RAM, every texture on screen: levels 0-5 are scaled copies of level 0, e.g. a 512x256 road to
 * 16x8; levels 6 and 7 are all zero), so a level past 5 reads texel 0 (a flat dark band on far road).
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
    "uniform int uHigh, uGamma, uRes, uEx;\n"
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
    "            return tilePixel(l, (x - h) & 511, (y + vs) & 511, tpri, opaque);\n"
    "        }\n"
    "        /* the two layers side by side make one 1024-wide strip; widescreen reads on past the edges */\n"
    "        if ((hv & 0x200u) == 0u) l ^= 1;\n"
    "        int q = (x - h) & 1023;\n"
    "        if (q < 512) l ^= 1;\n"
    "        return tilePixel(l, q & 511, (y + vs) & 511, tpri, opaque);\n"
    "    }\n"
    "    int sx;\n"
    "    if ((hscr & 0x8000u) != 0u) sx = int((0u - rd16(0x4000 + 0x200 * L + y)) & 0x1ffu);\n"
    "    else sx = int((0u - hscr) & 0x1ffu);\n"
    "    int sy = int(vscr & 0x1ffu) + y;\n"
    "    /* a single 512-wide layer has nothing beyond the 496 shown (its last 16 columns are never on\n"
    "       screen and may hold anything), so widescreen leaves it out past the edges */\n"
    "    if (x < 0 || x >= 496) return NONE;\n"
    "    uint m = rd16((L >= 2 ? 0x6800 : 0x6000) + y * 4 + (x >> 7));\n"
    "    if ((L & 1) != 0) m = ~m & 0xffffu;\n"
    "    if ((m & (0x8000u >> uint((x & 127) >> 3))) != 0u) return NONE;\n"
    "    return tilePixel(L, (x + sx) & 511, sy & 511, tpri, opaque);\n"
    "}\n"
    "uint xl(int ch, uint c) { return texelFetch(uXlat, ivec2(0x40, ch * 32 + int((c >> uint(ch * 5)) & 31u)), 0).r & 0xffu; }\n"
    "void main()\n"
    "{\n"
    "    ivec2 p = ivec2(int(gl_FragCoord.x) / uRes - uEx, 383 - int(gl_FragCoord.y) / uRes);\n"
    "    uint v = 0u;\n"
    "    if (uHigh != 0 && (p.x < 0 || p.x >= 496)) {\n"
    "        discard;\n"
    "    } else if (uHigh == 0) {\n"
    "        bool hit = false;\n"
    "        for (int L = 3; L >= 2; --L) { uint r = layerPixel(L, p.x, p.y, 0u, true); if (r != NONE) { v = r; hit = true; } }\n"
    "        for (int L = 1; L >= 0; --L) { uint r = layerPixel(L, p.x, p.y, 0u, false); if (r != NONE) { v = r; hit = true; } }\n"
    "        /* widescreen sides where no layer carries on (2D art ends at the 4:3 edge): black */\n"
    "        if (!hit && (p.x < 0 || p.x >= 496)) { oColor = vec4(0.0, 0.0, 0.0, 1.0); return; }\n"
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
    "uniform vec2 uCrtc, uWide;   /* frame width, extra width each side (native pixels) */\n"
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
    "    gl_Position = vec4(((sx + uWide.y) / uWide.x * 2.0 - 1.0) * aPos.z, (1.0 - sy / 384.0 * 2.0) * aPos.z, 0.0, aPos.z);\n"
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
    "uniform int uGamma, uRes, uEx;\n"
    "uniform int uDither, uFilter;   /* dither 0 off (blend), 1 native pixels, 2 output pixels; filter 0 nearest */\n"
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
    "    if (uFilter == 0) { uf = uf >= 0x80u ? 0x100u : 0u; vf = vf >= 0x80u ? 0x100u : 0u; }\n"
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
    "    ivec2 px = ivec2(int(gl_FragCoord.x) / uRes - uEx, 383 - int(gl_FragCoord.y) / uRes);\n"
    "    if (px.x < vp.x || px.x > vp.y || px.y < vp.z || px.y > vp.w) discard;\n"
    "    uint th0 = uint(h.x) & 0xffffu, th1 = uint(h.x) >> 16, th2 = uint(h.y) & 0xffffu, th3 = uint(h.y) >> 16;\n"
    "    uint renderer = (th0 >> 13) & 3u;\n"
    "    bool checker = ((th0 >> 15) & 1u) != 0u;   /* the hardware translucency: every other pixel */\n"
    "    if (checker && uDither == 1 && ((px.x ^ px.y) & 1) == 0) discard;\n"
    "    if (checker && uDither == 2 && ((int(gl_FragCoord.x) ^ int(gl_FragCoord.y)) & 1) == 0) discard;\n"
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
    "        int maxLevel = min(findMSB(min(texw, texh)) - 1, 5);   /* the game stores mips to level 5 at most (below) */\n"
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
    "    oColor = vec4(c / 255.0, checker && uDither == 0 ? 0.5 : 1.0);\n"
    "}\n";

/* HUD: the high-priority tiles, drawn at 496x384 into their own layer, then placed on the frame.
 * Widescreen moves each HUD element as a whole: uCls holds one class per 8x8 cell of that layer
 * (1 = pinned to the left edge, 2 = centred, 3 = pinned to the right edge), so a frame pixel shows
 * the layer pixel that lands on it under its own element's shift. */
static const char *kHudFs =
    "#version 430\n"
    "out vec4 oColor;\n"
    "uniform sampler2D uHud;\n"
    "uniform usampler2D uCls;\n"
    "uniform int uRes, uEx;\n"
    "bool take(int sx, int y, uint k)\n"
    "{\n"
    "    if (sx < 0 || sx >= 496) return false;\n"
    "    vec4 c = texelFetch(uHud, ivec2(sx, y), 0);\n"
    "    if (c.a == 0.0 || texelFetch(uCls, ivec2(sx >> 3, y >> 3), 0).r != k) return false;\n"
    "    oColor = c;\n"
    "    return true;\n"
    "}\n"
    "void main()\n"
    "{\n"
    "    int x = int(gl_FragCoord.x) / uRes, y = int(gl_FragCoord.y) / uRes;\n"
    "    if (take(x - uEx, y, 2u) || take(x, y, 1u) || take(x - 2 * uEx, y, 3u)) return;\n"
    "    discard;\n"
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
    GLint pPal, pXlat, pGamma, pLog2, pCrtc, pWide, pRes, pEx, pDither, pFilter, uRes, uEx;
    int dither, filter;   /* graphics options (m2video_options) */
    GLuint hudProg, hudFbo, hudTex, clsTex;
    GLint hHud, hCls, hRes, hEx;
    int wide_w, ex, res_set, res, fb_w, fb_h; float aspect;   /* frame width (native pixels), extra each side, internal scale */
    uint8_t *hud_px, cls[48][62], occ[48][62];   /* per 8x8 cell of the HUD layer (rows bottom-up) */
    uint8_t prev_cls[48][62];                    /* last frame's side per cell (0 = empty) */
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
    V.hudProg = link(kVs, kHudFs);
    if (!V.prog || !V.polyProg || !V.hudProg) return 0;
    V.uRes = glGetUniformLocation(V.prog, "uRes");
    V.uEx = glGetUniformLocation(V.prog, "uEx");
    V.pWide = glGetUniformLocation(V.polyProg, "uWide");
    V.pRes = glGetUniformLocation(V.polyProg, "uRes");
    V.pEx = glGetUniformLocation(V.polyProg, "uEx");
    V.pDither = glGetUniformLocation(V.polyProg, "uDither");
    V.pFilter = glGetUniformLocation(V.polyProg, "uFilter");
    V.hHud = glGetUniformLocation(V.hudProg, "uHud");
    V.hCls = glGetUniformLocation(V.hudProg, "uCls");
    V.hRes = glGetUniformLocation(V.hudProg, "uRes");
    V.hEx = glGetUniformLocation(V.hudProg, "uEx");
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
    V.clsTex = utex(GL_R8UI, 62, 48);
    /* frame (sized in m2video_frame) and the native-resolution HUD layer */
    glGenTextures(1, &V.fboTex);
    glGenFramebuffers(1, &V.fbo);
    glGenTextures(1, &V.hudTex);
    glBindTexture(GL_TEXTURE_2D, V.hudTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 496, 384, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glGenFramebuffers(1, &V.hudFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, V.hudFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, V.hudTex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { fprintf(stderr, "video: framebuffer incomplete\n"); return 0; }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    V.hud_px = malloc(496 * 384 * 4);
    if (!V.wide_w) m2video_config(496, 0, 1);
    if (!V.dither && !V.filter) { V.dither = 1; V.filter = 1; }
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

/* Widescreen: HUD polygons move with the HUD. They are the ones in a small viewport (minimap), those
 * projected from a centre point away from the middle of the screen (turbo gauge), and those nearer
 * than the scene ever comes (speedometer needle, z < 1). One drawn over a 2D HUD element moves with
 * that element (needle with the dial, grip picture with its banner). With no 2D HUD under it, only a small
 * viewport goes to the left or right edge (if it lies in that part of the screen); full-screen 3D stays.
 * Returns the x shift. */
/* screen bounds of a polygon (pixels, y down); returns whether all its points are nearer than z 1 */
static int poly_bounds(const M2Poly *p, int crtc_x, int crtc_y, float b[4])
{
    int near_all = 1;
    b[0] = b[2] = 1e9f; b[1] = b[3] = -1e9f;
    for (int k = 0; k < p->n; k++) {
        float z = p->z[k] > 1e-6f ? p->z[k] : 1e-6f;
        float x = (float)(crtc_x + p->center[0]) + p->x[k] / z;
        float y = (float)(384 - p->center[1] + crtc_y) - p->y[k] / z;
        if (x < b[0]) b[0] = x;
        if (x > b[1]) b[1] = x;
        if (y < b[2]) b[2] = y;
        if (y > b[3]) b[3] = y;
        if (p->z[k] >= 1.0f) near_all = 0;
    }
    return near_all;
}

/* Polygons are decided as whole models, never one by one, so a model is never split apart:
 * off-centre projections (turbo gauge, the select screens' planets) by viewport and centre, and the
 * near ones (speedometer needle, the championship screen's initials) by runs of consecutive polygons
 * in the display list or sharing a corner, with the same viewport and centre. Each member gets the group's
 * screen bounds. A near group that shares a corner with a polygon that is not near is scenery and stays. */
static float *hud_gb;      /* per polygon of the frame (list order): group bounds */
static uint8_t *hud_gin;   /* per polygon: 1 = in a group */
static size_t hud_gcap, hud_icap;

static int is_off_centre(const M2Poly *p, int crtc_x)
{
    return p->viewport[2] - p->viewport[0] >= 480 && (p->center[0] + crtc_x < 208 || p->center[0] + crtc_x > 288);
}

static int same_view(const M2Poly *a, const M2Poly *b)
{
    return a->center[0] == b->center[0] && a->center[1] == b->center[1] && a->viewport[0] == b->viewport[0] &&
           a->viewport[1] == b->viewport[1] && a->viewport[2] == b->viewport[2] && a->viewport[3] == b->viewport[3];
}

static void grow_bounds(float *g, const float *b)
{
    if (b[0] < g[0]) g[0] = b[0];
    if (b[1] > g[1]) g[1] = b[1];
    if (b[2] < g[2]) g[2] = b[2];
    if (b[3] > g[3]) g[3] = b[3];
}

typedef struct { uint32_t key[3]; int poly; } HudCorner;
static int *hud_uf;                 /* per polygon: union-find parent, -1 = not a near polygon */
static HudCorner *hud_hash;
static uint8_t *hud_far, *hud_gfar; /* polygon / group touches a polygon that is not near */
static size_t hud_ucap, hud_hcap, hud_fcap, hud_gfcap;

static int uf_root(int k)
{
    while (hud_uf[k] != k) { hud_uf[k] = hud_uf[hud_uf[k]]; k = hud_uf[k]; }
    return k;
}

static void uf_join(int a, int b)
{
    a = uf_root(a); b = uf_root(b);
    if (a != b) hud_uf[a < b ? b : a] = a < b ? a : b;
}

static void hud_groups_build(const M2Frame *f, int crtc_x, int crtc_y)
{
    if (V.ex == 0) return;
    hud_gb = grow(hud_gb, &hud_gcap, (size_t)f->count * 4, sizeof(float));
    hud_gin = grow(hud_gin, &hud_icap, (size_t)f->count, 1);
    memset(hud_gin, 0, (size_t)f->count);
    float b[4];
    /* off-centre: one group per viewport and centre */
    for (int i = 0; i < f->count; i++) {
        const M2Poly *p = &f->polys[i];
        if (hud_gin[i] || !is_off_centre(p, crtc_x)) continue;
        float g[4] = { 1e9f, -1e9f, 1e9f, -1e9f };
        for (int j = i; j < f->count; j++)
            if (!hud_gin[j] && same_view(&f->polys[j], p)) { poly_bounds(&f->polys[j], crtc_x, crtc_y, b); grow_bounds(g, b); hud_gin[j] = 2; }
        for (int j = i; j < f->count; j++)
            if (hud_gin[j] == 2) { memcpy(&hud_gb[j * 4], g, sizeof g); hud_gin[j] = 1; }
    }
    /* near: whole models. Near polygons (all points nearer than z 1) with the same viewport and centre are
     * joined when they come one after another in the list (the championship initials) or share a corner
     * anywhere in the frame (one mesh); a group sharing a corner with a polygon that is not near is part of
     * a bigger model passing the camera (a planet), scenery: it stays. */
    int n = f->count;
    hud_uf = grow(hud_uf, &hud_ucap, (size_t)n, sizeof(int));
    for (int k = 0; k < n; k++) {
        const M2Poly *p = &f->polys[k];
        int cand = !hud_gin[k] && p->viewport[2] - p->viewport[0] >= 480 && poly_bounds(p, crtc_x, crtc_y, b);
        hud_uf[k] = cand ? k : -1;
        if (cand && k > 0 && hud_uf[k - 1] >= 0 && same_view(&f->polys[k - 1], p)) uf_join(k - 1, k);
    }
    /* corners: a hash of every full-viewport polygon corner (exact camera-space floats) */
    size_t hn = 1;
    while (hn < (size_t)n * 16) hn <<= 1;
    hud_hash = grow(hud_hash, &hud_hcap, hn, sizeof(HudCorner));
    memset(hud_hash, 0xff, hn * sizeof(HudCorner));
    hud_far = grow(hud_far, &hud_fcap, (size_t)n, 1);
    memset(hud_far, 0, (size_t)n);
    for (int k = 0; k < n; k++) {
        const M2Poly *p = &f->polys[k];
        if (p->viewport[2] - p->viewport[0] < 480 || (hud_gin[k] && hud_uf[k] < 0)) continue;
        for (int v = 0; v < p->n; v++) {
            uint32_t key[3];
            memcpy(&key[0], &p->x[v], 4); memcpy(&key[1], &p->y[v], 4); memcpy(&key[2], &p->z[v], 4);
            uint32_t hsh = (key[0] * 73856093u) ^ (key[1] * 19349663u) ^ (key[2] * 83492791u) ^ (uint32_t)(p->center[0] * 2654435761u);
            for (size_t h = hsh & (hn - 1);; h = (h + 1) & (hn - 1)) {
                HudCorner *c = &hud_hash[h];
                if (c->poly < 0) { memcpy(c->key, key, sizeof key); c->poly = k; break; }
                if (memcmp(c->key, key, sizeof key) || !same_view(&f->polys[c->poly], p)) continue;
                int a = c->poly, ca = hud_uf[a] >= 0, cb = hud_uf[k] >= 0;
                if (ca && cb) uf_join(a, k);
                else if (ca && !hud_gin[k]) hud_far[a] = 1;
                else if (cb && !hud_gin[a]) hud_far[k] = 1;
                break;
            }
        }
    }
    /* each group: its screen extent, and whether any member touches a far polygon */
    hud_gfar = grow(hud_gfar, &hud_gfcap, (size_t)n, 1);
    memset(hud_gfar, 0, (size_t)n);
    for (int k = 0; k < n; k++) {
        if (hud_uf[k] < 0) continue;
        int r = uf_root(k);
        if (r == k) { float *g = &hud_gb[r * 4]; g[0] = g[2] = 1e9f; g[1] = g[3] = -1e9f; }
    }
    for (int k = 0; k < n; k++) {
        if (hud_uf[k] < 0) continue;
        int r = uf_root(k);
        poly_bounds(&f->polys[k], crtc_x, crtc_y, b);
        grow_bounds(&hud_gb[r * 4], b);
        if (hud_far[k]) hud_gfar[r] = 1;
    }
    for (int k = 0; k < n; k++) {
        if (hud_uf[k] < 0) continue;
        int r = uf_root(k);
        if (r != k) memcpy(&hud_gb[k * 4], &hud_gb[r * 4], 4 * sizeof(float));
        hud_gin[k] = hud_gfar[r] ? 3 : 1;
    }
}

static int hud_poly_shift(const M2Poly *p, int idx, int crtc_x, int crtc_y)
{
    if (V.ex == 0) return 0;
    float x0, x1, y0, y1;   /* screen pixels, y down */
    if (p->viewport[2] - p->viewport[0] < 480) {
        x0 = (float)(p->viewport[0] + crtc_x); x1 = (float)(p->viewport[2] + crtc_x);
        y0 = (float)(384 - p->viewport[3] + crtc_y); y1 = (float)(384 - p->viewport[1] + crtc_y);
    } else {
        if (hud_gin[idx] != 1) return 0;
        const float *b = &hud_gb[idx * 4];
        x0 = b[0]; x1 = b[1]; y0 = b[2]; y1 = b[3];
    }
    /* the 2D HUD under it: the class most of its covered cells have */
    int votes[4] = { 0 };
    int cx0 = (int)x0 >> 3, cx1 = (int)x1 >> 3, ry0 = (int)y0 >> 3, ry1 = (int)y1 >> 3;
    if (cx0 < 0) cx0 = 0;
    if (cx1 > 61) cx1 = 61;
    if (ry0 < 0) ry0 = 0;
    if (ry1 > 47) ry1 = 47;
    for (int ry = ry0; ry <= ry1; ry++)
        for (int cx = cx0; cx <= cx1; cx++) {
            int cy = 47 - ry;
            if (V.occ[cy][cx]) votes[V.cls[cy][cx] & 3]++;
        }
    int best = 0;
    for (int k = 1; k < 4; k++) if (votes[k] > votes[best]) best = k;
    if (votes[best] > 0) return best == 1 ? -V.ex : best == 3 ? V.ex : 0;
    /* nothing of the 2D HUD under it: a small viewport (the minimap) still goes to its side of the screen;
     * full-screen 3D stays where the game put it (a model close to the camera, as in the ending, is scenery) */
    if (p->viewport[2] - p->viewport[0] < 480) {
        if (x1 <= 208) return -V.ex;
        if (x0 >= 288) return V.ex;
    }
    return 0;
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
    hud_groups_build(f, in->crtc_x, in->crtc_y);
    for (int k = 0; k < f->count; k++) {
        const M2Poly *p = &f->polys[V.order[k]];
        int32_t *I = &V.info[k * 12];
        I[0] = p->th[0] | (p->th[1] << 16);
        I[1] = p->th[2] | (p->th[3] << 16);
        I[2] = p->luma;
        I[3] = p->texlod;
        int shift = hud_poly_shift(p, V.order[k], in->crtc_x, in->crtc_y);
        I[4] = p->center[0] + shift; I[5] = p->center[1]; I[6] = 0; I[7] = 0;
        /* MAME: rectangle(vp0 + xoffs, vp2 + xoffs, 384 - vp3 + yoffs, 384 - vp1 + yoffs), clipped to the screen */
        int x0 = p->viewport[0] + in->crtc_x + shift, x1 = p->viewport[2] + in->crtc_x + shift;
        int y0 = 384 - p->viewport[3] + in->crtc_y, y1 = 384 - p->viewport[1] + in->crtc_y;
        I[8] = x0 < -V.ex ? -V.ex : x0; I[9] = x1 > 495 + V.ex ? 495 + V.ex : x1; I[10] = y0 < 0 ? 0 : y0; I[11] = y1 > 383 ? 383 : y1;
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

void m2video_options(int dither, int filter)
{
    V.dither = dither;
    V.filter = filter;
}

void m2video_config(int wide_w, float aspect, int res)
{
    V.aspect = aspect > 0 ? aspect : (float)((wide_w < 496 ? 496 : wide_w) / 384.0);
    if (wide_w < 496) wide_w = 496;
    V.wide_w = (wide_w + 1) & ~1;
    V.ex = (V.wide_w - 496) / 2;
    V.res_set = res;
    m2geo_wide_extra = V.ex;
}

/* Widescreen HUD: group the HUD layer's 8x8 cells into elements (cells up to 3 apart join up), then
 * pin elements lying in the left or right part of the screen to that edge; the rest stay centred. */
static void classify_hud(void)
{
    static int16_t stack[48 * 62][2];
    memset(V.occ, 0, sizeof V.occ);
    memset(V.cls, 2, sizeof V.cls);
    if (V.ex == 0) return;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, V.hudFbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, 496, 384, GL_RGBA, GL_UNSIGNED_BYTE, V.hud_px);
    for (int y = 0; y < 384; y++)
        for (int x = 0; x < 496; x++)
            if (V.hud_px[(y * 496 + x) * 4 + 3]) V.occ[y >> 3][x >> 3] = 1;
    /* A cell shown unchanged since the last frame keeps an edge side it had (the map stays put when TIME
     * EXTENDED flashes next to it); every other cell is grouped only with other such cells (up to 3 apart)
     * and placed by its group's extent, so new or changing art (a tutorial banner) moves as a whole. */
    static uint8_t prev_px[496 * 384 * 4], keep[48][62];
    for (int cy = 0; cy < 48; cy++)
        for (int cx = 0; cx < 62; cx++) {
            keep[cy][cx] = 0;
            uint8_t m = V.prev_cls[cy][cx];
            if (!V.occ[cy][cx] || (m != 1 && m != 3)) continue;
            int same = 1;
            for (int y = cy * 8; same && y < cy * 8 + 8; y++) {
                int x0 = cx * 8, n = (cx * 8 + 8 > 496 ? 496 - x0 : 8) * 4;
                same = !memcmp(&V.hud_px[(y * 496 + x0) * 4], &prev_px[(y * 496 + x0) * 4], (size_t)n);
            }
            if (same) { keep[cy][cx] = 1; V.cls[cy][cx] = m; }
        }
    memcpy(prev_px, V.hud_px, sizeof prev_px);
    static uint8_t seen[48][62];
    memset(seen, 0, sizeof seen);
    static int16_t members[48 * 62][2];
    for (int cy = 0; cy < 48; cy++)
        for (int cx = 0; cx < 62; cx++) {
            if (!V.occ[cy][cx] || keep[cy][cx] || seen[cy][cx]) continue;
            int sp = 0, nm = 0, x0 = cx, x1 = cx;
            seen[cy][cx] = 1;
            stack[sp][0] = (int16_t)cx; stack[sp][1] = (int16_t)cy; sp++;
            while (sp) {
                sp--;
                int px = stack[sp][0], py = stack[sp][1];
                members[nm][0] = (int16_t)px; members[nm][1] = (int16_t)py; nm++;
                if (px < x0) x0 = px;
                if (px > x1) x1 = px;
                for (int dy = -3; dy <= 3; dy++)
                    for (int dx = -3; dx <= 3; dx++) {
                        int nx = px + dx, ny = py + dy;
                        if (nx < 0 || nx >= 62 || ny < 0 || ny >= 48 || !V.occ[ny][nx] || keep[ny][nx] || seen[ny][nx]) continue;
                        seen[ny][nx] = 1;
                        stack[sp][0] = (int16_t)nx; stack[sp][1] = (int16_t)ny; sp++;
                    }
            }
            /* element spans pixels x0*8 .. x1*8+7 */
            uint8_t k = 2;
            if (x1 * 8 + 8 <= 208) k = 1;
            else if (x0 * 8 >= 288) k = 3;
            for (int i = 0; i < nm; i++) V.cls[members[i][1]][members[i][0]] = k;
        }
    /* remember each shown cell's side for the next frame */
    for (int cy = 0; cy < 48; cy++)
        for (int cx = 0; cx < 62; cx++) V.prev_cls[cy][cx] = V.occ[cy][cx] ? V.cls[cy][cx] : 0;
}

void m2video_frame(const M2Video *in, int win_w, int win_h)
{
    /* frame size: wide_w x 384 native pixels, times the internal scale (0 = follow the window) */
    int res = V.res_set;
    if (res <= 0) {
        int dh = win_h;
        if (win_h * V.aspect > win_w) dh = (int)(win_w / V.aspect);
        res = (dh + 383) / 384;
    }
    if (res < 1) res = 1;
    if (res > 8) res = 8;
    if (res != V.res || V.fb_w != V.wide_w * res) {
        V.res = res;
        V.fb_w = V.wide_w * res;
        V.fb_h = 384 * res;
        glBindTexture(GL_TEXTURE_2D, V.fboTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, V.fb_w, V.fb_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glBindFramebuffer(GL_FRAMEBUFFER, V.fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, V.fboTex, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) fprintf(stderr, "video: framebuffer incomplete (%dx%d)\n", V.fb_w, V.fb_h);
    }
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

    /* HUD layer first, at native resolution, so its elements can be placed for the frame width */
    glBindFramebuffer(GL_FRAMEBUFFER, V.hudFbo);
    glViewport(0, 0, 496, 384);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(V.prog);
    glBindVertexArray(V.vao);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, V.tiles);
    glUniform1i(V.uSheet, 0);
    glUniform1i(V.uPal, 1);
    glUniform1i(V.uXlat, 2);
    glUniform1i(V.uGamma, V.gamma);
    glUniform1i(V.uRes, 1);
    glUniform1i(V.uEx, 0);
    glUniform1i(V.uHigh, 1);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    classify_hud();
    glActiveTexture(GL_TEXTURE0 + 3);
    glBindTexture(GL_TEXTURE_2D, V.clsTex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 62, 48, GL_RED_INTEGER, GL_UNSIGNED_BYTE, V.cls);
    glActiveTexture(GL_TEXTURE0 + 4);
    glBindTexture(GL_TEXTURE_2D, V.hudTex);

    glBindFramebuffer(GL_FRAMEBUFFER, V.fbo);
    glViewport(0, 0, V.fb_w, V.fb_h);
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
    glUniform1i(V.uRes, V.res);
    glUniform1i(V.uEx, V.ex);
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
        glUniform2f(V.pWide, (float)V.wide_w, (float)V.ex);
        glUniform1i(V.pRes, V.res);
        glUniform1i(V.pEx, V.ex);
        glUniform1i(V.pDither, V.dither);
        glUniform1i(V.pFilter, V.filter);
        if (V.dither == 0) { glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); }
        glDrawArrays(GL_TRIANGLES, 0, nv);
        glDisable(GL_BLEND);
    }

    /* high-priority tiles: the HUD layer, element by element */
    glUseProgram(V.hudProg);
    glBindVertexArray(V.vao);
    glUniform1i(V.hHud, 4);
    glUniform1i(V.hCls, 3);
    glUniform1i(V.hRes, V.res);
    glUniform1i(V.hEx, V.ex);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    /* scale to the window, keeping the frame's shape (bars fill the rest) */
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, win_w, win_h);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    int dw = win_w, dh = (int)(win_w / V.aspect + 0.5f);
    if (dh > win_h) { dh = win_h; dw = (int)(win_h * V.aspect + 0.5f); }
    int dx = (win_w - dw) / 2, dy = (win_h - dh) / 2;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, V.fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, V.fb_w, V.fb_h, dx, dy, dx + dw, dy + dh, GL_COLOR_BUFFER_BIT,
                      V.fb_h > dh ? GL_LINEAR : GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}
