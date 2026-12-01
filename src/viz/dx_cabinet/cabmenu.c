/* DX cabinet visualizer: the F6 options menu, drawn over the picture (the port's F1 menu style, src/ui/menu.c). */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "video/glload.h"

#define GL_R8 0x8229
#define GL_RED 0x1903
#define GL_CLAMP_TO_EDGE 0x812F
enum { AT_W = 1024, AT_H = 512, CELL_W = 64, CELL_H = 64, FONT_PX = 44 };
static struct {
    GLuint prog, vao, vbo, tex;
    GLint uScreen, uFont;
    float adv[96];
    float *v; int nv, cap;
    int ok;
} G;

static const char *kVs =
    "#version 430 core\n"
    "layout(location = 0) in vec2 aPos;\n"
    "layout(location = 1) in vec2 aUV;\n"
    "layout(location = 2) in vec4 aCol;\n"
    "uniform vec2 uScreen;\n"
    "out vec2 vUV; out vec4 vCol;\n"
    "void main() { vUV = aUV; vCol = aCol; gl_Position = vec4(aPos.x / uScreen.x * 2.0 - 1.0, 1.0 - aPos.y / uScreen.y * 2.0, 0.0, 1.0); }\n";
static const char *kFs =
    "#version 430 core\n"
    "uniform sampler2D uFont;\n"
    "in vec2 vUV; in vec4 vCol; out vec4 o;\n"
    "void main() { float a = vUV.x < 0.0 ? 1.0 : texture(uFont, vUV).r; o = vec4(vCol.rgb, vCol.a * a); }\n";

static GLuint shader(GLenum t, const char *src)
{
    GLuint s = glCreateShader(t);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    return s;
}

static void build_font(void)
{
    HDC dc = CreateCompatibleDC(NULL);
    BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), AT_W, -AT_H, 1, 32, BI_RGB } };
    uint32_t *px = NULL;
    HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0);
    HGDIOBJ obm = SelectObject(dc, bm);
    HFONT f = CreateFontA(-FONT_PX, 0, 0, 0, FW_HEAVY, TRUE, 0, 0, ANSI_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                          ANTIALIASED_QUALITY, DEFAULT_PITCH, "Arial");
    HGDIOBJ of = SelectObject(dc, f);
    memset(px, 0, (size_t)AT_W * AT_H * 4);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    for (int ch = 32; ch < 128; ch++) {
        int i = ch - 32, x = (i % 16) * CELL_W, y = (i / 16) * CELL_H;
        char s = (char)ch;
        SIZE sz;
        GetTextExtentPoint32A(dc, &s, 1, &sz);
        G.adv[i] = (float)sz.cx;
        TextOutA(dc, x + 4, y + 4, &s, 1);
    }
    GdiFlush();
    uint8_t *a = malloc((size_t)AT_W * AT_H);
    for (int i = 0; i < AT_W * AT_H; i++) a[i] = (uint8_t)(px[i] >> 8);
    glGenTextures(1, &G.tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, G.tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, AT_W, AT_H, 0, GL_RED, GL_UNSIGNED_BYTE, a);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    free(a);
    SelectObject(dc, of); DeleteObject(f);
    SelectObject(dc, obm); DeleteObject(bm);
    DeleteDC(dc);
}

static int gfx_init(void)
{
    if (G.ok) return 1;
    G.prog = glCreateProgram();
    glAttachShader(G.prog, shader(GL_VERTEX_SHADER, kVs)); glAttachShader(G.prog, shader(GL_FRAGMENT_SHADER, kFs));
    glLinkProgram(G.prog);
    GLint ok = 0;
    glGetProgramiv(G.prog, GL_LINK_STATUS, &ok);
    if (!ok) return 0;
    G.uScreen = glGetUniformLocation(G.prog, "uScreen");
    G.uFont = glGetUniformLocation(G.prog, "uFont");
    glGenVertexArrays(1, &G.vao);
    glGenBuffers(1, &G.vbo);
    glBindVertexArray(G.vao);
    glBindBuffer(GL_ARRAY_BUFFER, G.vbo);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void *)(2 * sizeof(float)));
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void *)(4 * sizeof(float)));
    glEnableVertexAttribArray(0); glEnableVertexAttribArray(1); glEnableVertexAttribArray(2);
    build_font();
    G.ok = 1;
    return 1;
}

static void vtx(float x, float y, float u, float v, const float *c)
{
    if (G.nv + 1 > G.cap) { G.cap = G.cap ? G.cap * 2 : 4096; G.v = realloc(G.v, (size_t)G.cap * 8 * sizeof(float)); }
    float *o = &G.v[G.nv++ * 8];
    o[0] = x; o[1] = y; o[2] = u; o[3] = v; o[4] = c[0]; o[5] = c[1]; o[6] = c[2]; o[7] = c[3];
}
static void quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, const float *c)
{
    vtx(x0, y0, u0, v0, c); vtx(x1, y0, u1, v0, c); vtx(x1, y1, u1, v1, c);
    vtx(x0, y0, u0, v0, c); vtx(x1, y1, u1, v1, c); vtx(x0, y1, u0, v1, c);
}
static void rect(float x0, float y0, float x1, float y1, const float *c) { quad(x0, y0, x1, y1, -1, -1, -1, -1, c); }
static void slant(float x0, float y0, float x1, float y1, float k, const float *c)
{
    vtx(x0 + k, y0, -1, -1, c); vtx(x1 + k, y0, -1, -1, c); vtx(x1, y1, -1, -1, c);
    vtx(x0 + k, y0, -1, -1, c); vtx(x1, y1, -1, -1, c); vtx(x0, y1, -1, -1, c);
}
static float text_w(const char *s, float px)
{
    float w = 0, k = px / FONT_PX;
    for (; *s; s++) if ((unsigned char)*s >= 32 && (unsigned char)*s < 128) w += G.adv[*s - 32] * k;
    return w;
}
static void text(float x, float y, const char *s, float px, const float *c)
{
    float k = px / FONT_PX;
    for (; *s; s++) {
        if ((unsigned char)*s < 32 || (unsigned char)*s >= 128) continue;
        int i = *s - 32;
        float cx = (float)((i % 16) * CELL_W), cy = (float)((i / 16) * CELL_H);
        quad(x - 4 * k, y - 4 * k, x + (CELL_W - 4) * k, y + (CELL_H - 4) * k,
             cx / AT_W, cy / AT_H, (cx + CELL_W) / AT_W, (cy + CELL_H) / AT_H, c);
        x += G.adv[i] * k;
    }
}
static void text_shadow(float x, float y, const char *s, float px, const float *c)
{
    static const float sh[4] = { 0, 0, 0, 0.8f };
    text(x + px * 0.06f, y + px * 0.06f, s, px, sh);
    text(x, y, s, px, c);
}

/* labels / values (value NULL: an action row); sel the highlighted row */
void cabmenu_draw(int w, int h, const char *title, const char *sub, const char **labels, const char **values, int n, int sel,
                  const char *help, float t)
{
    if (!gfx_init()) return;
    static const float panel[4] = { 0.05f, 0.05f, 0.07f, 0.88f }, orange[4] = { 1.0f, 0.42f, 0.0f, 1 },
        red[4] = { 0.78f, 0.08f, 0.04f, 1 }, white[4] = { 1, 1, 1, 1 }, grey[4] = { 0.62f, 0.62f, 0.66f, 1 },
        yellow[4] = { 1.0f, 0.82f, 0.2f, 1 }, line[4] = { 1, 1, 1, 0.08f };
    G.nv = 0;
    float s = h / 768.0f;
    if (w / 1024.0f < s) s = w / 1024.0f;
    float fs = 26 * s, row = 38 * s, pw = 720 * s, ph = 130 * s + row * n + 64 * s;
    float px0 = (w - pw) / 2, py0 = (h - ph) / 2, px1 = px0 + pw, py1 = py0 + ph;
    rect(px0, py0, px1, py1, panel);
    slant(px0, py0 + 20 * s, px0 + pw * 0.62f, py0 + 80 * s, 20 * s, orange);
    rect(px0, py0 + 80 * s, px1, py0 + 84 * s, orange);
    text_shadow(px0 + 36 * s, py0 + 28 * s, title, 42 * s, white);
    text(px0 + pw * 0.66f, py0 + 44 * s, sub, 22 * s, grey);
    float y = py0 + 108 * s;
    for (int i = 0; i < n; i++, y += row) {
        int on = i == sel;
        if (on) {
            float pulse = 0.85f + 0.15f * (float)sin(t * 6.0);
            float c[4] = { red[0] * pulse, red[1], red[2], 1 };
            slant(px0 + 18 * s, y, px1 - 36 * s, y + row - 6 * s, 12 * s, c);
        } else if (i < n - 1) rect(px0 + 36 * s, y + row - 4 * s, px1 - 36 * s, y + row - 3 * s, line);
        float ty = y + (row - 6 * s - fs) / 2 - 2 * s;
        text_shadow(px0 + 50 * s, ty, labels[i], fs, on ? white : grey);
        if (values[i]) {
            float vw = text_w(values[i], fs), vx = px1 - 80 * s - vw;
            text_shadow(vx, ty, values[i], fs, on ? yellow : white);
            if (on) { text_shadow(vx - 34 * s, ty, "<", fs, white); text_shadow(px1 - 68 * s, ty, ">", fs, white); }
        }
    }
    rect(px0, py1 - 56 * s, px1, py1 - 54 * s, line);
    text(px0 + 36 * s, py1 - 46 * s, help, 19 * s, grey);
    const char *keys = "UP/DOWN  LEFT/RIGHT  ENTER  F6 OR ESC: CLOSE";
    text(px1 - 36 * s - text_w(keys, 16 * s), py1 - 22 * s, keys, 16 * s, grey);

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, w, h);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(G.prog);
    glUniform2f(G.uScreen, (float)w, (float)h);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, G.tex);
    glUniform1i(G.uFont, 0);
    glBindVertexArray(G.vao);
    glBindBuffer(GL_ARRAY_BUFFER, G.vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)G.nv * 8 * sizeof(float)), G.v, GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, G.nv);
    glDisable(GL_BLEND);
}
